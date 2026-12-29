/**
 * JavaScript DOM API Bridge Implementation
 *
 * Bridges Lambda's Element data model and Radiant's DomElement/DomDocument
 * to provide standard DOM manipulation APIs callable from JIT-compiled JavaScript.
 *
 * Wrapping: Radiant DOM nodes and document proxy objects are branded native
 * VMaps owned by the module bridge.
 */

#include "dom.h"
#include "../module/radiant/script_runner_host.hpp"
#include "../module/radiant/event_adapter.hpp"
#include "dom_graphics.h"
#include "dom_style.h"
#include "dom_collection_types.h"
#include "dom_host_engine.h"
#include "dom_core.h"
#include "realm/dom_realm.h"
#include "dom_engine.h"
#include "dom_realm_hooks.h"
#include "dom_events.h"
#include "dom_selection.h"
#include "dom_history.h"
#include "dom_xhr.h"
#include "dom_cssom.h"
#include "../js/js_runtime.h"
#include "../js/js_event_loop.h"
#include "../js/js_props.h"
#include "../js/js_property_attrs.h"
#include "../js/js_runtime_state.hpp"
#include "../js/js_function.hpp"
#include "../js/js_interp.hpp"
#include "dom_platform.h"
#include "dom_observers.h"
#include "dom_canvas.h"
#include "../lambda-data.hpp"
#include "../lambda.hpp"
#include "lib/math_utils.h"
#include "../jube/jube_registry.h"
#include "../jube/jube_interface.h"
#include "../runtime/gc/gc_heap.h"
#include "../runtime/async.h"
#include "../runtime/concurrency.h"
#include "lambda/io/mark_builder.hpp"
#include "lambda/io/mark_editor.hpp"
#include "lambda/core/mark_reader.hpp"
#include "lambda/format/html-defs.h"
#include "lambda/input/input.hpp"
#include "lambda/input/input-parsers.h"
#include "../module/radiant/radiant_input_value.hpp"
#include "../module/radiant/radiant_dom_bridge.hpp"
#include "radiant/select_options.hpp"
#include "radiant/form_controls.hpp"
#include "lib/log.h"
#include "lib/mem.h"
#include "lib/arraylist.hpp"
#include "lib/mem_factory.h"
#include "lib/escape.h"
#include "lib/strbuf.h"
#include "lib/mempool.h"
#include "lib/mem_grow.hpp"
#include "radiant/tagged.hpp"

extern "C" void heap_register_gc_root(uint64_t* slot);
extern "C" void heap_unregister_gc_weak(uint64_t* slot);
extern Item js_make_number(double d);
extern "C" Item dom_form_submit_bridge(Item form_item);
extern "C" Item dom_form_request_submit_bridge(Item form_item, Item submitter);
extern "C" const char* dom_input_type_lower(void* dom_elem);
static bool dom_get_indeterminate(DomElement* element);
static bool dom_radio_group_has_checked(DomElement* element);
#include "lib/arena.h"
#include "lib/str.h"
#include "lib/utf.h"
#include "lib/url.h"
#include "lambda/input/css/dom_element.hpp"
#include "lambda/input/css/dom_node.hpp"
#include "lambda/input/css/dom_lifecycle.hpp"
#include "lambda/input/css/css_parser.hpp"
#include "lambda/input/css/css_engine.hpp"
#include "lambda/input/css/css_style_node.hpp"
#include "lambda/input/css/css_formatter.hpp"
#include "lambda/input/css/selector_matcher.hpp"
#include "lambda/network/cookie_jar.h"
#include "lambda/network/network_resource_manager.h"
#include "lambda/network/public_suffix.h"
#include "lambda/io/input-allocation-context.h"
#include "radiant/view.hpp"
#include "radiant/radiant.hpp"
#include "radiant/event.hpp"
#include "radiant/event_host.hpp"
#include "radiant/layout.hpp"
#include "radiant/render.hpp"
#include "radiant/svg_hit.hpp"
#include "radiant/svg_geometry_context.hpp"
#include "radiant/dom_mutation_state.hpp"
#include "radiant/dom_mutation_record.hpp"
#include "radiant/stylesheet_sync.hpp"
#include "radiant/dom_backed_tree.hpp"
#include "lambda/input/html5/html5_parser.h"
#include "lib/hashmap.h"
#include "lib/hashmap_typed.hpp"
#include "lib/re2_glue.hpp"

extern "C" Item vmap_new(void);
extern "C" Item vmap_backing_get(VMap* vm, Item key);
extern "C" bool vmap_backing_set(VMap* vm, Item key, Item value);
extern void free_document(DomDocument* doc);
extern __thread EvalContext* context;
void parse_xml(Input* input, const char* xml_string);

struct DomOwnedDocumentResource : DomDocumentResourceData {
    RuntimeResourceTable* table;
    DomDocument* document;
    uint32_t id;
};

static void dom_owned_document_destroyed(DomDocumentResourceData* data) {
    DomOwnedDocumentResource* resource = (DomOwnedDocumentResource*)data;
    // explicit document destruction must detach its evaluator's pending close.
    if (resource->id) {
        runtime_resource_table_forget_owned(resource->table, resource->document, resource->id);
    }
    mem_free(resource);
}

static void dom_close_owned_document(void* data) {
    DomOwnedDocumentResource* resource = (DomOwnedDocumentResource*)data;
    // the table invalidates the row before invoking a reentrant native close.
    resource->id = 0;
    free_document(resource->document);
}

extern "C" bool dom_retain_owned_document(void* native_document) {
    DomDocument* document = (DomDocument*)native_document;
    // A pending retirement cannot acquire another runtime owner mid-join.
    if (!document || document->destroying || lambda_document_lifetime_guard_active(document) || !context) return false;
    for (DomDocumentResource* entry = document->resources; entry; entry = entry->next) {
        if (entry->destroy == dom_owned_document_destroyed)
            return ((DomOwnedDocumentResource*)entry->data.get())->id != 0;
    }
    RuntimeResourceTable* table = runtime_resource_table_context_ensure(context);
    if (!table) return false;
    DomOwnedDocumentResource* resource = (DomOwnedDocumentResource*)mem_calloc(
        1, sizeof(*resource), MEM_CAT_LAYOUT);
    if (!resource) return false;
    resource->table = table;
    resource->document = document;
    static const RuntimeResourceDescriptor descriptor = {
        RUNTIME_RESOURCE_DOM_DOCUMENT, RUNTIME_RESOURCE_GROUP_NONE, "DOMDocument"
    };
    resource->id = runtime_resource_table_add_native_owned(table, document,
        &descriptor, dom_close_owned_document, resource);
    // Publish the document marker only after the runtime owns a close row;
    // otherwise an allocation failure makes a later retry falsely succeed.
    if (!resource->id || !dom_document_add_resource(document, resource, dom_owned_document_destroyed)) {
        if (resource->id) runtime_resource_table_forget_owned(table, document, resource->id);
        mem_free(resource);
        return false;
    }
    return true;
}

#include <cstring>
#include <cctype>
#include <cmath>
#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include "lib/mem.h"

// JS undefined helpers (matching js_runtime.cpp encoding)
static inline bool is_js_undefined(Item val) {
    return get_type_id(val) == LMD_TYPE_UNDEFINED;
}

static inline Item js_string_key(const char* s) {
    return js_name_item(s);
}

struct DomScrollOperationOverride {
    bool active;
    float x, y;
    DomScrollBehavior behavior;
};

static thread_local DomScrollOperationOverride dom_scroll_operation_override = {};

static bool dom_scroll_should_animate(DomElement* elem) {
    if (dom_scroll_operation_override.active) {
        if (dom_scroll_operation_override.behavior == DOM_SCROLL_BEHAVIOR_INSTANT)
            return false;
        if (dom_scroll_operation_override.behavior == DOM_SCROLL_BEHAVIOR_SMOOTH)
            return true;
    }
    // The absent native scroll property has the engine's auto behavior.
    return elem && elem->scroller &&
        dom_engine_scroll_property(elem)->scroll_behavior == CSS_VALUE_SMOOTH;
}

static DomScrollBehavior dom_scroll_behavior_from_item(Item value) {
    const char* name = fn_to_cstr(value);
    if (name && strcmp(name, "smooth") == 0) return DOM_SCROLL_BEHAVIOR_SMOOTH;
    if (name && strcmp(name, "instant") == 0) return DOM_SCROLL_BEHAVIOR_INSTANT;
    return DOM_SCROLL_BEHAVIOR_AUTO;
}

// Pre-order walk over `node` and its following siblings, descending into each
// element's children. `visit` returns false to skip that element's subtree.
// Four call sites used to spell this out with a recursive std::function
// lambda; a plain function pointer keeps the traversal out of <functional>
// (CLAUDE.md rule 3).
typedef bool (*DomElementVisit)(DomElement* elem, void* ctx);

static void dom_walk_elements(DomNode* node, DomElementVisit visit, void* ctx) {
    while (node) {
        if (node->is_element()) {
            DomElement* elem = (DomElement*)node;
            if (visit(elem, ctx)) dom_walk_elements(elem->first_child, visit, ctx);
        }
        node = node->next_sibling;
    }
}

static bool dom_subtree_has_frames(DomNode* node) {
    DomElement* element = node ? node->as_element() : nullptr;
    if (!element) return false;
    bool found = view_is_document_frame(element);
    dom_walk_elements(element->first_child, [](DomElement* child, void* context) {
        bool* found = (bool*)context;
        if (!*found) *found = view_is_document_frame(child);
        return !*found;
    }, &found);
    return found;
}

static void _collect_form_controls_rec(DomNode* node, Item arr);
static bool _is_listed_form_control(DomElement* elem);
static bool _get_selectedness(DomElement* opt);
static void _select_normalize_native(DomElement* select);

static const char* dom_to_attr_cstr(Item value) {
    Item str_value = js_to_string(value);
    const char* s = fn_to_cstr(str_value);
    return s ? s : "";
}

static const char* dom_to_dom_string_cstr(Item value) {
    Item string_value = js_to_string(value);
    return fn_to_cstr(string_value);
}
extern "C" StrView dom_item_text_view(Item item) {
    if (!is_text_type_id(item._type_id)) return {};
    return {item.get_chars(), item.get_len()};
}

static Item dom_string_from_view(StrView text) {
    return text.str ? Item{.item = s2it(heap_create_name(text.str, text.length))} : ItemNull;
}

static bool dom_identifier_has_nul(Item item) {
    StrView text = dom_item_text_view(item);
    return text.str && memchr(text.str, 0, text.length);
}

JS_FORWARD_RETURN(const char*, dom_to_attribute_cstr, (Item value), dom_to_attr_cstr, (value))

// Forward declarations
extern "C" Item js_data_transfer_new_with_strings(const char* text_plain,
                                                  const char* text_html);
extern "C" Item dom_add_event_listener_bridge(Item target_item, Item type,
                                                 Item callback, Item opts);
extern "C" Item dom_remove_event_listener_bridge(Item target_item, Item type,
                                                    Item callback, Item opts);
extern "C" Item dom_dispatch_event_bridge(Item target_item, Item event_item);
extern "C" void dom_after_srcdoc_set(void* dom_elem);
#include "dom_ops.h"

// Per-control dirty flags are element bits (ESO112); these two are the only
// door to them and are used well before their definitions.
static bool dom_expando_flag_is(DomElement* elem, const char* name);
static void dom_expando_flag_set(DomElement* elem, const char* name, Item value);

static Item dom_dialog_store_return_value(DomElement* element, Item text_value) {
    DomStyleRareExt* storage = element->ensure_rare_ext();
    const char* text = fn_to_cstr(text_value);
    const char* copy = storage && element->doc
        ? pool_strdup(element->doc->document_pool, text ? text : "") : nullptr;
    if (!copy) return js_throw_type_error("Dialog return value storage is unavailable");
    storage->dialog_return_value = lam::own(copy);
    return text_value;
}

using DomGaugeField = double HtmlGaugeValues::*;

static DomGaugeField dom_gauge_field(DomElement* element, const char* property) {
    NameId tag = element->tag();
    if (tag != MARKUP_NAME_PROGRESS && tag != MARKUP_NAME_METER) return nullptr;
    if (!dom_element_is_html_tag(element, tag)) return nullptr;
    if (!strcmp(property, "value")) return &HtmlGaugeValues::value;
    if (!strcmp(property, "max")) return &HtmlGaugeValues::maximum;
    if (tag == MARKUP_NAME_PROGRESS) return nullptr;
    if (!strcmp(property, "min")) return &HtmlGaugeValues::minimum;
    if (!strcmp(property, "low")) return &HtmlGaugeValues::low;
    if (!strcmp(property, "high")) return &HtmlGaugeValues::high;
    if (!strcmp(property, "optimum")) return &HtmlGaugeValues::optimum;
    return nullptr;
}

static Item dom_set_gauge_field(Item element, Item property, Item value, bool positive) {
    RootFrame roots(4);
    Rooted<Item> owner(roots, element), key(roots, property), original(roots, value);
    Rooted<Item> converted(roots, js_to_number(original.get()));
    JS_RETURN_IF_ERROR(converted.get());
    double numeric = 0.0;
    if (!item_try_to_double(converted.get(), &numeric) || !isfinite(numeric))
        return dom_raise_type_error("Gauge values must be finite");
    if (positive && numeric <= 0.0) return original.get();
    converted.set(js_to_string(converted.get()));
    JS_RETURN_IF_ERROR(converted.get());
    dom_core_set_attribute(owner.get(), key.get(), converted.get());
    return original.get();
}

extern "C" Item radiant_dom_element_operation(Item elem_item,
                                                JubeDomElementOperation operation,
                                                Item* args, int argc);

DomElement* build_dom_tree_from_element(Element* elem, DomDocument* doc, DomElement* parent);
void dom_register_named_elements(DomElement* root);
static bool dom_node_is_connected(DomNode* node);
static DomElement* _nearest_select_for_node(DomNode* node);
static void _select_ask_for_reset(DomElement* sel);
static void dom_update_selected_content(DomElement* select, bool initialize = false);
static void dom_initialize_selected_content(DomDocument* doc);
static void dom_note_selected_content_mutation(DomNode* root, bool inserting);
static bool _get_selectedness(DomElement* opt);
static Item dom_svg_get_transform_list(DomElement* elem);
static Item dom_svg_get_animated_class_name(DomElement* elem);
static Item dom_svg_create_transform(void);
static Item dom_svg_create_transform_from_matrix(Item matrix);
static Html5Parser* dom_create_fragment_parser(DomDocument* doc,
                                               DomElement* context = nullptr,
                                               Input* scratch = nullptr) {
    if (!doc || !doc->document_pool || !doc->input || !doc->input->arena) {
        return nullptr;
    }
    Input* input = scratch ? scratch : doc->input;
    Html5Parser* parser = html5_fragment_parser_create(scratch ? scratch->pool : doc->document_pool,
        input->arena, input, context ? context->tag_name() : nullptr,
        context && dom_element_is_svg(context));
    // A temporary plain Input still feeds DOM insertion APIs.
    if (parser) parser->decode_json_ld = false;
    return parser;
}

static bool dom_replace_inner_html(DomElement* elem, StrView markup,
                                   bool notify_mutation, bool declarative = false);
static DomElement* dom_template_contents(DomElement* element);

static String* dom_fragment_text(Item item) {
    String* s = it2s(item);
    // The HTML fragment parser can return zero-length string tokens around
    // element boundaries; browsers do not expose those as empty Text nodes.
    return (s && s->len > 0) ? s : nullptr;
}

enum class DomFragmentScriptMode { inert, parser_inserted, dynamic };

static void dom_set_fragment_script_state(DomElement* root, DomFragmentScriptMode mode) {
    for (DomNode* node = root; node;) {
        DomElement* element = node->as_element();
        if (dom_element_is_html_tag(element, MARKUP_NAME_SCRIPT)) {
            if (DomStyleRareExt* state = element->ensure_rare_ext()) {
                state->script_already_started = mode == DomFragmentScriptMode::inert;
                state->script_parser_pending = mode == DomFragmentScriptMode::parser_inserted;
                state->script_parser_inserted = mode == DomFragmentScriptMode::parser_inserted;
            }
        }
        // A parser-inserted template holds a separate, unscheduled source tree.
        bool descend = element && (mode == DomFragmentScriptMode::inert ||
            !dom_element_is_html_tag(element, MARKUP_NAME_TEMPLATE));
        if (element && element->shadow_root_element())
            dom_set_fragment_script_state(element->shadow_root_element(), mode);
        node = descend && element->first_child ? element->first_child.get() : dom_next_after_subtree(root, node);
    }
}

// Fragment roots can be comments as well as layout elements; the element builder skips them.
static DomNode* dom_build_fragment_node(Item item, DomDocument* doc, DomElement* context,
                                       DomFragmentScriptMode script_mode = DomFragmentScriptMode::inert,
                                       bool retain_source = true) {
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_STRING) {
        String* text = dom_fragment_text(item);
        // each occurrence needs independent storage before backing edits relink its siblings.
        return text ? DomText::create_detached_copy(doc, text->chars, text->len) : nullptr;
    }
    if (type != LMD_TYPE_ELEMENT || !item.element || !item.element->type) return nullptr;
    const char* tag = ((TypeElmt*)item.element->type)->name.str;
    if (dom_is_comment_tag(tag)) {
        if (!retain_source) item = MarkBuilder(doc->input).deep_copy_for_dom(item);
        return get_type_id(item) == LMD_TYPE_ELEMENT ? dom_comment_create_detached(item.element, doc) : nullptr;
    }
    DomElement* root = build_dom_tree_from_element_detached(item.element, doc, context, retain_source);
    if (root) dom_set_fragment_script_state(root, script_mode);
    return root;
}

// Reserved-attribute filter: attribute names starting with "__lambda_" are used
// internally (e.g. createElementNS records the namespace URI as
// "__lambda_ns_uri") and must not leak through JS-facing attribute
// enumeration, getAttribute lookup, or serialization.
JS_FORWARD_STATIC_EXPRESSION(bool, dom_is_internal_attr, (const char* name),
    dom_attribute_is_internal(name))
// ============================================================================
// Unique type markers for DOM-adjacent Maps
// ============================================================================

// Sentinels for native style host VMaps.
static const char js_computed_style_vmap_marker = 0;
static const char js_inline_style_vmap_marker = 0;
static const char js_foreign_doc_vmap_marker = 0;
static const char js_web_animation_vmap_marker = 0;
static const char js_web_keyframe_effect_vmap_marker = 0;

extern "C" const void* radiant_dom_inline_style_host_type(void);
extern "C" const void* radiant_dom_computed_style_host_type(void);
extern "C" const void* radiant_dom_document_host_type(void);
extern "C" const void* radiant_dom_foreign_document_host_type(void);

// Legacy style map markers are accepted only by type predicates during migration.
static TypeMap js_computed_style_marker = {};
static TypeMap js_inline_style_marker = {};

struct JsWebAnimationHost {
    CssWebAnimationState* state;
    uint64_t sequence;
};

struct JsWebKeyframeEffectHost {
    CssKeyframes* keyframes;
    CssWebAnimationTiming timing;
};

// Cached JS wrappers are owned by the active EvalContext, not this translation
// unit. The root range is registered while a context is bound, before any
// allocation can publish one of these values.
#define dom_implementation_item (js_runtime_state.dom.implementation)
#define js_document_default_view (js_runtime_state.dom.default_view)
#define js_document_title_value (js_runtime_state.dom.title)
#define js_document_fonts_value (js_runtime_state.dom.fonts)
#define dom_web_animation_wrappers (js_runtime_state.dom.web_animation_wrappers)
#define dom_web_animation_private_name (js_runtime_state.dom.web_animation_private_name)
JS_FORWARD_STATIC_EXPRESSION(bool, dom_ensure_roots, (void), (js_active_runtime_state && js_root_vector_ensure_registered(&js_runtime_state.dom)))

#define js_document_design_mode (js_runtime_state.dom.design_mode)
#define js_document_active_element (js_runtime_state.dom.active_element)
static Item dom_document_element_from_point(DomDocument* doc,
                                               Item x_arg,
                                               Item y_arg);
static DomElement* dom_offset_parent_element(DomElement* elem);
static int64_t dom_offset_coordinate(DomElement* elem, bool x_axis);
static Item dom_svg_create_matrix(void);
static Item dom_svg_create_point(void);
extern "C" Item dom_get_bounding_client_rect_bridge(void* dom_elem);
extern "C" bool dom_ensure_geometry_snapshot(DomDocument* doc);

// ============================================================================
// Thread-local DOM document context
// ============================================================================

#define _js_current_document (js_runtime_state.dom.current_document)
#define _js_current_ui_context (js_runtime_state.dom.current_ui_context)
// True when a long-lived host (the Radiant `view` window / event_sim loop) owns
// the reflow cycle and pumps the JS event loop across the document's lifetime.
// In that mode geometry queries must NOT rebuild the view tree from under the
// live renderer, and load-time setTimeout(0) callbacks are deferred to the
// host's post-commit pump. The transient `lambda.exe js` document session leaves
// this false and keeps the self-contained rebuild-on-demand behaviour.
#define _js_host_driven_loop (js_runtime_state.dom.host_driven_loop)

extern "C" void dom_set_host_driven_loop(bool enabled) {
    if (!js_active_runtime_state) return;
    _js_host_driven_loop = enabled;
}
JS_FORWARD_EXPRESSION(bool, dom_is_host_driven_loop, (void), (_js_host_driven_loop))
// The "main" document — the one bound by dom_set_document at page load.
// Foreign documents created via document.implementation.create*Document are
// distinct: they have a null defaultView and getSelection() returns null per
// HTML spec, even when the foreign-doc dispatcher temporarily swaps them in
// as _js_current_document.
#define _js_main_document (js_runtime_state.dom.main_document)

struct JsCssFontRequest {
    CssFontLoad* native;
    DomDocument* document;
    JsCssFontRequest* next;
    JsCssFontRequest** link;
    uint32_t id;
};

static void js_close_css_font_request(void* data) {
    auto* request = (JsCssFontRequest*)data;
    if (request->link) {
        *request->link = request->next;
        if (request->next) request->next->link = request->link;
    }
    dom_engine_css_font_load_destroy(request->native);
    mem_free(request);
}

static Item js_css_font_exception(const char* name, const char* message) {
    RootFrame roots(2);
    Rooted<Item> kind(roots, js_name_item(name));
    Rooted<Item> text(roots, js_name_item(message));
    return js_domexception_new(text.get(), kind.get());
}

static Item js_css_font_define_field(Item face, const char* name, Item value) {
    RootFrame roots(1);
    Rooted<Item> field(roots, value);
    return js_define_own_key_storage(face, js_name_item(name), field.get());
}

static Item js_css_font_loaded_faces(const CssFontLoad* request) {
    RootFrame roots(4);
    Rooted<Item> result(roots, js_array_new(0));
    JS_RETURN_IF_ERROR(result.get());
    Rooted<Item> constructor(roots, js_get_global_property(js_name_item("FontFace")));
    Rooted<Item> prototype(roots, js_is_callable(constructor.get())
        ? js_get_key_cstr(constructor.get(), "prototype") : ItemNull);
    Rooted<Item> face(roots, ItemNull);
    CssFontLoadFaceInfo info;
    for (size_t i = 0; dom_engine_css_font_load_face(request, i, &info); i++) {
        face.set(js_new_object());
        JS_RETURN_IF_ERROR(face.get());
        JS_RETURN_IF_ERROR(js_css_font_define_field(face.get(), "family", make_string_item(info.family)));
        JS_RETURN_IF_ERROR(js_css_font_define_field(face.get(), "style", make_string_item(info.style)));
        JS_RETURN_IF_ERROR(js_css_font_define_field(face.get(), "weight", make_string_item(info.weight)));
        JS_RETURN_IF_ERROR(js_css_font_define_field(face.get(), "status", js_name_item("loaded")));
        JS_RETURN_IF_ERROR(js_css_font_define_field(face.get(), "loaded", js_promise_resolve(face.get())));
        if (js_is_object_value(prototype.get())) js_set_prototype(face.get(), prototype.get());
        JS_RETURN_IF_ERROR(js_array_push(result.get(), face.get()));
    }
    return result.get();
}

static void js_finish_css_font_load(Item owner, const CssFontLoad* request, CssFontLoadStatus status) {
    RootFrame roots(2);
    Rooted<Item> promise(roots, owner);
    Rooted<Item> result(roots, ItemNull);
    if (status == CSS_FONT_LOAD_LOADED) {
        result.set(js_css_font_loaded_faces(request));
        if (!item_is_error(result.get())) {
            js_promise_fulfill_existing(promise.get(), result.get());
            return;
        }
    }
    result.set(status == CSS_FONT_LOAD_SYNTAX
        ? js_css_font_exception("SyntaxError", "Invalid font shorthand")
        : js_css_font_exception("NetworkError", "The selected font could not be loaded"));
    js_promise_reject_existing(promise.get(), result.get());
}

extern "C" void js_dom_css_font_load_poll_pending(void) {
    JsCssFontRequest** owner = &js_runtime_state.event_loop->font_loads;
    if (!*owner) return;
    RuntimeResourceTable* table = runtime_resource_table_context(context);
    for (JsCssFontRequest* request = *owner; request;) {
        CssFontLoadStatus status = request->document == _js_main_document
            ? dom_engine_css_font_load_poll(request->document, request->native) : CSS_FONT_LOAD_FAILED;
        if (status == CSS_FONT_LOAD_PENDING) {
            request = request->next;
            continue;
        }
        // Detach before settling: a thenable getter can run script and reenter this checkpoint.
        RootFrame roots(1);
        uint32_t id = request->id;
        uint32_t next = request->next ? request->next->id : 0;
        Rooted<Item> promise(roots, runtime_resource_table_value(table,
            runtime_resource_table_entry_owned(table, owner, id)));
        CssFontLoad* native = request->native;
        request->native = nullptr;
        runtime_resource_table_remove_owned(table, owner, id);
        js_finish_css_font_load(promise.get(), native, status);
        dom_engine_css_font_load_destroy(native);
        request = (JsCssFontRequest*)runtime_resource_table_user_data_owned(table, owner, next);
    }
}

static Item js_document_font_set_match(DomDocument* document, Item* args, int argc,
    CssFontLoad** request, CssFontLoadStatus* status) {
    RootFrame roots(2);
    Rooted<Item> sample(roots, argc > 1 ? args[1] : make_js_undefined());
    Rooted<Item> font(roots, js_to_string(args[0]));
    JS_RETURN_IF_ERROR(font.get());
    sample.set(js_to_string(get_type_id(sample.get()) == LMD_TYPE_UNDEFINED
        ? js_name_item(" ") : sample.get()));
    JS_RETURN_IF_ERROR(sample.get());
    const String* font_spec = it2s(font.get());
    const String* sample_text = it2s(sample.get());
    *request = dom_engine_css_font_load_begin(document, font_spec->chars, font_spec->len,
        sample_text->chars, sample_text->len, status);
    return ItemNull;
}

static Item js_document_font_set_check(Item, Item receiver, Item* args, int argc, uint64_t*) {
    if (receiver.item != js_document_fonts_value.item || argc == 0) {
        return js_throw_type_error("FontFaceSet.check requires a font");
    }
    CssFontLoadStatus status;
    CssFontLoad* native = nullptr;
    JS_RETURN_IF_ERROR(js_document_font_set_match(_js_main_document, args, argc, &native, &status));
    // Checking only observes decoded faces. Polling could begin a transfer.
    bool loaded = status == CSS_FONT_LOAD_LOADED ||
        (status == CSS_FONT_LOAD_PENDING && dom_engine_css_font_load_check(native));
    dom_engine_css_font_load_destroy(native);
    if (status == CSS_FONT_LOAD_SYNTAX) {
        return js_throw_value(js_css_font_exception("SyntaxError", "Invalid font shorthand"));
    }
    return (Item){.item = b2it(loaded)};
}

static Item js_document_font_set_load(Item, Item receiver, Item* args, int argc, uint64_t*) {
    if (receiver.item != js_document_fonts_value.item || argc == 0) {
        return js_promise_from_completion(js_throw_type_error("FontFaceSet.load requires a font"));
    }
    DomDocument* document = _js_main_document;
    CssFontLoadStatus status;
    CssFontLoad* native = nullptr;
    Item matched = js_document_font_set_match(document, args, argc, &native, &status);
    if (item_is_error(matched)) return js_promise_from_completion(matched);

    RootFrame roots(1);
    Rooted<Item> promise(roots, js_promise_create_pending());
    if (!js_promise_is(promise.get())) {
        dom_engine_css_font_load_destroy(native);
        return ItemError;
    }
    if (status == CSS_FONT_LOAD_PENDING) status = dom_engine_css_font_load_poll(document, native);
    if (status != CSS_FONT_LOAD_PENDING) {
        js_finish_css_font_load(promise.get(), native, status);
        dom_engine_css_font_load_destroy(native);
        return promise.get();
    }

    auto* request = (JsCssFontRequest*)mem_calloc(1, sizeof(JsCssFontRequest), MEM_CAT_LAYOUT);
    if (request) {
        static const RuntimeResourceDescriptor descriptor = {
            RUNTIME_RESOURCE_DOM_FONT_LOAD, RUNTIME_RESOURCE_GROUP_NONE, "FontFaceSet.load"
        };
        JsCssFontRequest** owner = &js_runtime_state.event_loop->font_loads;
        request->native = native;
        request->document = document;
        request->id = runtime_resource_table_add_owned(runtime_resource_table_context_ensure(context),
            owner, promise.get(), &descriptor, js_close_css_font_request, request, false);
        if (request->id) {
            request->link = owner;
            request->next = *owner;
            if (*owner) (*owner)->link = &request->next;
            *owner = request;
            return promise.get();
        }
        mem_free(request);
    }
    dom_engine_css_font_load_destroy(native);
    js_finish_css_font_load(promise.get(), nullptr, CSS_FONT_LOAD_FAILED);
    return promise.get();
}

static Item js_create_document_fonts_object(void) {
    RootFrame roots(3);
    // font-set listeners use the shared EventTarget registry, not own method shims.
    Rooted<Item> fonts(roots, js_create_event_target());
    // retain the existing ready-promise policy; font-resource completion is separate.
    // promise creation and property-name interning can collect either unpublished value (D6.3.3).
    Rooted<Item> ready(roots, dom_realm_promise_resolve(make_js_undefined()));
    dom_realm_set_cstr(fonts.get(), "ready", ready.get());
    Rooted<Item> method(roots, js_new_native_payload_function(js_document_font_set_load, 0, 1));
    js_set_function_name(method.get(), js_name_item("load"));
    dom_realm_set_cstr(fonts.get(), "load", method.get());
    method.set(js_new_native_payload_function(js_document_font_set_check, 0, 1));
    js_set_function_name(method.get(), js_name_item("check"));
    dom_realm_set_cstr(fonts.get(), "check", method.get());
    return fonts.get();
}

// Forward decls (defined further down in the foreign-doc / iframe section).
extern "C" bool dom_doc_has_browsing_context(void* doc);
extern "C" void dom_doc_mark_has_browsing_context(void* doc);
static Url* dom_make_fallback_url(const char* raw_url);

static inline DocState* dom_current_state();



extern "C" void* dom_node_owner_document_bridge(void* node) {
    return dom_node_ancestor_document((DomNode*)node);
}

static DomDocument* dom_mutation_document(DomNode* target, DomNode* parent) {
    DomDocument* doc = dom_node_ancestor_document(target);
    if (!doc) doc = dom_node_ancestor_document(parent);
    return doc ? doc : _js_current_document;
}

static DomElement* dom_prepare_children_for_mutation(DomElement* parent, DomNode* changed_child = nullptr) {
    DomNode* source = dom_source_inclusive_ancestor(parent);
    if (!source || !source->is_element()) return nullptr;
    // Without an engine the former unwrap hook was a no-op.
    if (!dom_host_engine_ops()) return source->as_element();
    return dom_engine_prepare_children_mutation(source->as_element(), changed_child);
}

static DocState* dom_state_for_nodes(DomNode* target, DomNode* parent) {
    DomDocument* doc = dom_mutation_document(target, parent);
    return doc ? doc->state : nullptr;
}

static inline void dom_record_mutation_detail(DomJsMutationKind kind, DomNode* target,
        DomNode* parent, uint32_t sequence, const char* attribute_name = nullptr,
        CssPropertyCode presentation_property = CSS_PROPERTY_UNKNOWN) {
    parent = dom_source_inclusive_ancestor(parent);
    DomDocument* doc = dom_mutation_document(target, parent);
    radiant_dom_record_mutation_detail(doc, kind, target, parent, sequence,
                                       attribute_name, presentation_property);
}

// A host may retain generic DOM observations while applying an atomic edit
// transaction. The core stays usable without Radiant: its weak default simply
// publishes mutations immediately.
extern "C" __attribute__((weak)) bool dom_edit_transaction_defer_mutation(
        DomDocument* document, DomJsMutationKind kind, DomNode* target,
        DomNode* parent, const char* attribute_name, const char* old_value,
        size_t old_value_length) {
    (void)document;
    (void)kind;
    (void)target;
    (void)parent;
    (void)attribute_name;
    (void)old_value;
    (void)old_value_length;
    return false;
}

static void dom_mutation_notify_observers(DomJsMutationKind kind, DomNode* target,
        DomNode* parent, const char* attribute_name, const char* old_value,
        size_t old_value_length = SIZE_MAX) {
    dom_observers_mutation_notify(kind, target, parent, attribute_name, old_value, old_value_length);
    // native-only renderers have no realm in which to allocate a callback receiver.
    if (dom_realm_active() && kind == DOM_JS_MUTATION_ATTRIBUTE && target &&
            target->is_element() && attribute_name) {
        DomElement* element = target->as_element();
        StrView value = element->get_attribute_view(attribute_name);
        if (!value.str && element->has_attribute(attribute_name)) value.str = "";
        StrView old = {old_value, old_value_length == SIZE_MAX
            ? (old_value ? strlen(old_value) : 0) : old_value_length};
        dom_realm_custom_element_attribute(dom_wrap_element(element), attribute_name, old, value);
    }
}

struct DomScriptReaction {
    DomNodeRef script;
    DomScriptReaction* next;
    StrBuf* source;
};

static void dom_enqueue_script_reaction(DomDocument* document, DomNode* node) {
    DomElement* script = node ? node->as_element() : nullptr;
    if (!document->js.prepare_inline_script || document->scripting_disabled ||
        !dom_element_is_html_tag(script, MARKUP_NAME_SCRIPT) || !dom_node_is_connected(node) ||
        (script->rare_ext && (script->rare_ext->script_already_started || script->rare_ext->script_parser_pending))) return;
    auto* reaction = (DomScriptReaction*)mem_alloc(sizeof(DomScriptReaction), MEM_CAT_DOM);
    if (!reaction) return;
    reaction->script = dom_node_ref(script);
    reaction->next = nullptr;
    reaction->source = nullptr;
    if (!dom_node_pin(document, reaction->script, DOM_NODE_PIN_EVENT_QUEUE)) {
        mem_free(reaction);
        return;
    }
    DomJsRuntime& js = document->js;
    if (js.pending_scripts_tail) js.pending_scripts_tail->next = reaction;
    else js.pending_scripts = reaction;
    js.pending_scripts_tail = reaction;
}

static void dom_enqueue_connected_script_tree(DomDocument* document, DomNode* root) {
    if (!document || !document->js.prepare_inline_script) return;
    for (DomNode* node = root; node; node = dom_source_next_in_tree(root, node)) {
        dom_enqueue_script_reaction(document, node);
        DomElement* element = node->as_element();
        if (element && element->shadow_root_element())
            dom_enqueue_connected_script_tree(document, element->shadow_root_element());
    }
}

static void dom_release_script_reaction(DomDocument* document, DomScriptReaction*& head) {
    DomScriptReaction* reaction = head;
    head = reaction->next;
    dom_node_unpin(document, reaction->script, DOM_NODE_PIN_EVENT_QUEUE);
    if (reaction->source) strbuf_free(reaction->source);
    mem_free(reaction);
}

static void dom_drain_script_reactions(DomDocument* document) {
    DomJsRuntime& js = document->js;
    if (js.script_reaction_depth || !js.pending_scripts) return;
    // Nested insertions own a fresh batch. The outer candidates remain pinned
    // in document state until their turns, including across watchdog recovery.
    DomScriptReaction* stop = js.running_scripts;
    js.pending_scripts_tail->next = stop;
    js.running_scripts = js.pending_scripts;
    js.pending_scripts = js.pending_scripts_tail = nullptr;
    while (js.running_scripts != stop) {
        DomScriptReaction* reaction = js.running_scripts;
        DomNode* node = reaction->script.address;
        DomElement* script = node ? node->as_element() : nullptr;
        if (script && script->doc == document && !document->scripting_disabled &&
            dom_node_is_connected(node) && js.prepare_inline_script)
            js.prepare_inline_script(script, &reaction->source);
        dom_release_script_reaction(document, js.running_scripts);
    }
}

extern "C" void dom_clear_script_reactions(DomDocument* document) {
    if (!document) return;
    DomJsRuntime& js = document->js;
    while (js.pending_scripts) dom_release_script_reaction(document, js.pending_scripts);
    while (js.running_scripts) dom_release_script_reaction(document, js.running_scripts);
    js.pending_scripts_tail = nullptr;
    js.script_reaction_depth = 0;
}

static bool dom_update_slot_assignment(DomElement* slot, bool fallback_changed) {
    DomSlotAssignment assignment = dom_slot_assignment(slot);
    DomStyleRareExt* state = slot->rare_ext;
    size_t previous = state ? state->signaled_slot_assignment_count : 0;
    size_t count = 0;
    bool changed = false;
    for (DomNode* node = dom_slot_assigned_adjacent(assignment); node;
         node = dom_slot_assigned_adjacent(assignment, node)) {
        if (count >= previous || dom_node_ref_identity_compare(
            state->signaled_slot_assignment[count], dom_node_ref(node)) != 0) changed = true;
        count++;
    }
    changed = changed || count != previous;
    if (!changed) {
        if (fallback_changed && count == 0) dom_observers_signal_slot_change(slot);
        return false;
    }

    state = slot->ensure_rare_ext();
    if (!state) return false;
    Pool* pool = slot->storage_pool();
    DomNodeRef* assigned = count ? (DomNodeRef*)pool_calloc(pool, count * sizeof(DomNodeRef)) : nullptr;
    if (count && !assigned) return false;
    size_t index = 0;
    for (DomNode* node = dom_slot_assigned_adjacent(assignment); node;
         node = dom_slot_assigned_adjacent(assignment, node))
        assigned[index++] = dom_node_ref(node);
    // Only identities are retained. Removing a slottable does not keep it alive.
    pool_free(pool, state->signaled_slot_assignment.get());
    state->signaled_slot_assignment = lam::own_arr(assigned);
    state->signaled_slot_assignment_count = count;
    dom_observers_signal_slot_change(slot);
    return true;
}

static bool dom_update_slots_in_tree(DomNode* root, DomElement* changed_parent = nullptr) {
    bool changed = false;
    for (DomNode* node = root; node; node = dom_source_next_in_tree(root, node)) {
        DomElement* slot = node->as_element();
        if (dom_element_is_html_tag(slot, MARKUP_NAME_SLOT))
            changed |= dom_update_slot_assignment(slot, slot == changed_parent);
    }
    return changed;
}

static void dom_slots_after_child_change(DomElement* parent) {
    if (!parent || !parent->doc || !parent->doc->js.has_shadow_roots) return;
    dom_update_slots_in_tree(parent->shadow_root_element());
    dom_update_slots_in_tree(dom_shadow_root(parent), parent);
}

static void dom_slots_after_attribute_change(DomDocument* doc, DomNode* target, const char* name) {
    if (!doc->js.has_shadow_roots || !target || !name) return;
    if (str_ieq_cstr(name, "slot")) {
        DomNode* parent = dom_source_parent(target);
        DomElement* host = parent ? parent->as_element() : nullptr;
        if (host) dom_update_slots_in_tree(host->shadow_root_element());
    } else if (str_ieq_cstr(name, "name") &&
        dom_element_is_html_tag(target->as_element(), MARKUP_NAME_SLOT)) {
        dom_update_slots_in_tree(dom_shadow_root(target));
    }
}

static void dom_recheck_focus_in(DomElement* changed_element);
static void dom_popover_attribute_changed(DomElement* element);
static void dom_focus_open_popup(DomElement* element);

class DomScriptReactionScope {
public:
    explicit DomScriptReactionScope(DomDocument* document)
        : document_(document && document->js.prepare_inline_script ? document : nullptr) {
        if (document_) document_->js.script_reaction_depth++;
    }
    ~DomScriptReactionScope() {
        if (!document_) return;
        --document_->js.script_reaction_depth;
        dom_drain_script_reactions(document_);
    }
private:
    DomDocument* document_;
};

DomAttributeOldValue::DomAttributeOldValue(const char* value)
    : DomAttributeOldValue(value ? strview_from_cstr(value) : StrView{}) {}

DomAttributeOldValue::DomAttributeOldValue(StrView value) {
    // synthetic attribute storage can release these bytes on replacement.
    value_ = value.str ? mem_dup_n(value.str, value.length, MEM_CAT_DOM) : nullptr;
    // preserve absent versus unavailable old state when reporting mutations.
    length_ = value.str && !value_ ? SIZE_MAX : value.length;
}

DomAttributeOldValue::DomAttributeOldValue(DomElement* element, const char* name)
    : DomAttributeOldValue(element->get_attribute_view(name)) {}

DomAttributeOldValue::~DomAttributeOldValue() { mem_free(value_); }

// Record mutation detail for incremental cascade and layout decisions.
static inline void dom_mutation_notify(DomJsMutationKind kind = DOM_JS_MUTATION_UNKNOWN,
                                          DomNode* target = nullptr,
                                          DomNode* parent = nullptr,
                                          const char* attribute_name = nullptr,
                                          const char* old_value = nullptr,
                                          CssPropertyCode presentation_property = CSS_PROPERTY_UNKNOWN,
                                          bool recheck_focus = false,
                                          size_t old_value_length = SIZE_MAX) {
    parent = dom_source_inclusive_ancestor(parent);
    DomDocument* doc = dom_mutation_document(target, parent);
    if (!doc) return;

    if (kind == DOM_JS_MUTATION_ATTRIBUTE && attribute_name && str_ieq_cstr(attribute_name, "open")) {
        DomElement* element = target ? target->as_element() : nullptr;
        if (dom_element_is_html_tag(element, MARKUP_NAME_DIALOG) && !element->has_attribute("open")) {
            // Removing open ends the active close request, even when the handler reopens the dialog.
            if (element->rare_ext) {
                element->rare_ext->dialog_cancel_dispatching = false;
                element->rare_ext->dialog_previous_focus = {};
            }
            recheck_focus = true;
        }
    }
    if (dom_edit_transaction_defer_mutation(doc, kind, target, parent,
                                            attribute_name, old_value, old_value_length)) {
        return;
    }

    radiant_dom_mutation_begin(doc, kind, target, parent, attribute_name,
                               presentation_property, old_value, old_value_length);
    // Recheck after invalidating the cascade, before reflow validates focus.
    if (recheck_focus && target) dom_recheck_focus_in(target->as_element());
    // CSSOM retains a narrow rendering kind but still mutates the authored attribute.
    DomJsMutationKind observer_kind = attribute_name &&
        (kind == DOM_JS_MUTATION_INLINE_STYLE || kind == DOM_JS_MUTATION_STYLE_REPAINT)
        ? DOM_JS_MUTATION_ATTRIBUTE : kind;
    dom_mutation_notify_observers(observer_kind, target, parent, attribute_name, old_value, old_value_length);
    if (kind == DOM_JS_MUTATION_ATTRIBUTE) dom_slots_after_attribute_change(doc, target, attribute_name);
    radiant_dom_mutation_finish(doc, kind);
    if (kind == DOM_JS_MUTATION_ATTRIBUTE && attribute_name && str_ieq_cstr(attribute_name, "popover"))
        dom_popover_attribute_changed(target ? target->as_element() : nullptr);
    if (doc->js.prepare_inline_script) {
        if (kind == DOM_JS_MUTATION_TEXT || (kind == DOM_JS_MUTATION_ATTRIBUTE &&
                attribute_name && str_ieq_cstr(attribute_name, "src"))) {
            dom_enqueue_script_reaction(doc, target);
            if (kind == DOM_JS_MUTATION_TEXT && parent != target) dom_enqueue_script_reaction(doc, parent);
        } else if (kind == DOM_JS_MUTATION_CHILD_REMOVE) {
            dom_enqueue_script_reaction(doc, parent);
        }
        dom_drain_script_reactions(doc);
    }
}

extern "C" void dom_custom_elements_registry_changed(void) {
    // A new definition changes :defined across the document, so the next
    // cascade must revisit elements outside any mutation subtree.
    if (_js_current_document && _js_current_document->root) {
        dom_mutation_notify(DOM_JS_MUTATION_UNKNOWN,
            static_cast<DomNode*>(_js_current_document->root));
        dom_custom_element_tree_changed(_js_current_document->root, true);
    }
}

extern "C" void* dom_form_first_submitter(void* form_ptr, bool skip_disabled) {
    return radiant_form_first_submitter((DomElement*)form_ptr, skip_disabled);
}

extern "C" bool dom_css_element_is_default(void* element_ptr) {
    DomElement* element = (DomElement*)element_ptr;
    if (!element || !element->tag_name()) return false;
    if (str_icmp_cstr(element->tag_name(), "option") == 0) {
        return element->has_attribute("selected");
    }
    if (str_icmp_cstr(element->tag_name(), "input") == 0) {
        const char* type = dom_input_type_lower(element);
        if (strcmp(type, "checkbox") == 0 || strcmp(type, "radio") == 0) {
            return element->has_attribute("checked");
        }
    }
    if (!dom_is_submit_button((void*)element)) return false;
    DomElement* form = (DomElement*)dom_find_form_owner((void*)element);
    return form && dom_form_first_submitter(form, false) == element;
}

extern "C" bool dom_css_element_is_indeterminate(void* element_ptr) {
    DomElement* element = (DomElement*)element_ptr;
    if (!element || !element->tag_name()) return false;
    if (str_icmp_cstr(element->tag_name(), "progress") == 0) {
        return !element->has_attribute("value");
    }
    if (str_icmp_cstr(element->tag_name(), "input") != 0) return false;
    const char* type = dom_input_type_lower(element);
    if (strcmp(type, "checkbox") == 0) return dom_get_indeterminate(element);
    if (strcmp(type, "radio") == 0) return !dom_radio_group_has_checked(element);
    return false;
}

extern "C" void dom_notify_mutation(DomJsMutationKind kind, void* target, void* parent) {
    // Module-owned DOM setters must still publish mutations through the JS DOM ledger.
    dom_mutation_notify(kind, (DomNode*)target, (DomNode*)parent);
}

extern "C" void dom_notify_inline_style_mutation(DomElement* element,
        CssPropertyCode property, const char* old_value) {
    if (!element || !element->doc) return;
    // only attribute tests whose result can change need the broad selector cascade.
    bool dependency = dom_engine_inline_style_has_css_dependency(element->doc, element,
        old_value);
    dom_mutation_notify(dependency ? DOM_JS_MUTATION_ATTRIBUTE : dom_style_mutation_kind(property),
        element, element->parent, "style", old_value, dependency ? CSS_PROPERTY_UNKNOWN : property);
}
JS_FORWARD_VOID( dom_notify_mutation_detail, (DomJsMutationKind kind, void* target,                                                 void* parent, const char* attribute_name,                                                 const char* old_value), dom_mutation_notify, (kind, (DomNode*)target, (DomNode*)parent, attribute_name, old_value))

extern "C" void dom_notify_mutation_detail_n(DomJsMutationKind kind, void* target, void* parent,
        const char* attribute_name, const char* old_value, size_t old_value_length) {
    dom_mutation_notify(kind, (DomNode*)target, (DomNode*)parent, attribute_name, old_value,
                        CSS_PROPERTY_UNKNOWN, false, old_value_length);
}

extern "C" bool dom_has_committed_geometry_snapshot(void* dom_doc) {
    DomDocument* doc = (DomDocument*)dom_doc;
    // this predicate is intentionally side-effect free; geometry entry points
    // call dom_ensure_geometry_snapshot before inspecting the cached boxes.
    return doc && doc->view_tree && doc->view_tree->root;
}

static thread_local bool dom_geometry_flush_in_progress = false;

static bool dom_layout_document_snapshot(UiContext* uicon, DomDocument* doc, bool reflow) {
    // loader checkpoints precede the host binding; native style/effect sampling needs this document.
    DomDocument* saved_document = uicon->document;
    uicon->document = lam::up(doc);
    bool laid_out = dom_engine_layout_document(uicon, doc, reflow);
    uicon->document = lam::up(saved_document);
    return laid_out;
}

static bool dom_flush_pending_document_layout(UiContext* uicon, DomDocument* doc) {
    uint64_t before = doc->view_tree ? doc->view_tree->document_layout_count : 0;
    bool mutations = doc->js.mutation_count > 0;
    bool pending_scroll = doc->pending_scroll_into_view_target.address;
    // the engine checkpoint validates viewport/font/native style inputs too;
    // the mutation ledger alone cannot determine whether geometry is current.
    if (!dom_layout_document_snapshot(uicon, doc, true)) return false;
    return mutations || pending_scroll ||
        (doc->view_tree && doc->view_tree->document_layout_count != before);
}

extern "C" bool dom_ensure_geometry_snapshot(DomDocument* doc) {
    if (!doc) return false;
    // initial script layout can precede the loader's state acquisition; scroll geometry needs its owner now.
    if (dom_has_committed_geometry_snapshot(doc) && !doc->state && doc->js.host_ui_context &&
        !dom_engine_layout_active(doc)) dom_engine_document_ensure_state(doc, "dom_geometry_snapshot");
    // CSSOM scroll writes change sticky offsets immediately, without advancing the host's DOM commit.
    if (dom_has_committed_geometry_snapshot(doc)) dom_engine_resolve_scrolled_geometry(doc);
    // Host event turns expose their last committed tree. Re-entering layout
    // from a callback advances geometry before that turn has settled and
    // breaks the shared snapshot contract. Initial load has no snapshot yet,
    // so only completion/load handlers may establish one before reading geometry.
    if (doc->js.host_driven_loop && dom_has_committed_geometry_snapshot(doc)) {
        return dom_has_committed_geometry_snapshot(doc);
    }
    if (doc->js.host_driven_loop &&
            (!doc->js.ready_state || strcmp(doc->js.ready_state, "complete") != 0)) {
        return false;
    }
    // Native callers (including headless EventSim assertions) can run after
    // the script runtime has released its ambient UI pointer. The document's
    // host context remains the owner of its view tree in either call path.
    // A worker-loaded document may be queried after its caller's JS state has detached.
    UiContext* uicon = doc->js.host_ui_context
        ? (UiContext*)doc->js.host_ui_context
        : (js_active_runtime_state ? _js_current_ui_context : nullptr);
    if (!uicon || !uicon->headless) {
        return dom_has_committed_geometry_snapshot(doc);
    }
    if (dom_engine_layout_active(doc)) {
        // Resize/Intersection observers sample a completed pass before its
        // scratch scope unwinds. Reconciliation here would reset that live tree.
        return dom_has_committed_geometry_snapshot(doc);
    }
    if (dom_geometry_flush_in_progress) {
        return dom_has_committed_geometry_snapshot(doc);
    }

    dom_geometry_flush_in_progress = true;

    // Standalone callers synchronously flush style and layout. The host loop
    // above owns its event-turn commit boundary.
    if (doc->view_tree && doc->view_tree->root) {
        dom_flush_pending_document_layout(uicon, doc);
    } else if (doc->root && dom_engine_document_ensure_state(
                   doc, "dom_geometry_flush")) {
        ScriptRunnerHostLayoutScope host_layout;
        dom_layout_document_snapshot(uicon, doc, false);
    }

    dom_geometry_flush_in_progress = false;
    return dom_has_committed_geometry_snapshot(doc);
}

// delta_seconds < 0 advances one nominal 1/60 s frame; otherwise the scheduler
// advances by exactly that much. A delta, not an absolute time: a scheduler may
// have been aligned to the host clock, whose epoch differs from the virtual one.
static bool dom_tick_headless_animation_frame_by(double delta_seconds) {
    dom_commit_headless_layout();
    DomDocument* doc = _js_current_ui_context && _js_current_ui_context->document
        ? _js_current_ui_context->document : _js_current_document;
    double timestamp_ms = js_event_loop_virtual_clock_enabled()
        ? js_event_loop_virtual_clock_now_ms() : js_performance_monotonic_now_ms();
    bool frame_delivered = dom_engine_frame_tick(doc, timestamp_ms);
    DocState* state = doc && doc->state ? (DocState*)doc->state : nullptr;
    AnimationScheduler* scheduler = state ? state->animation_scheduler : nullptr;
    if (!state) return frame_delivered;
    // Batch documents have no native frame clock; advance the same scheduler
    // deterministically so transition events cannot remain queued forever.
    bool active = false;
    if (scheduler) {
        double now = scheduler->current_time +
            (delta_seconds >= 0.0 ? delta_seconds : 1.0 / 60.0);
        if (scheduler->has_active_animations) {
            active = dom_engine_document_tick_animation(
                doc, now, &state->dirty_tracker);
        } else if (scheduler->host_time_anchored && delta_seconds >= 0.0) {
            // Keep the scheduler's epoch aligned across idle virtual frames.
            // A resumed scene anchors its next driver to elapsed document time.
            scheduler->current_time = now;
        }
    }
    if (state->has_active_smooth_scroll) {
        double now = js_event_loop_virtual_clock_enabled()
            ? js_event_loop_virtual_clock_now_ms() / 1000.0
            : js_performance_monotonic_now_ms() / 1000.0;
        active = dom_engine_document_tick_smooth_scroll(doc, now) || active;
    }
    return active || frame_delivered;
}

extern "C" bool dom_tick_headless_animation_frame(void) {
    return dom_tick_headless_animation_frame_by(-1.0);
}

extern "C" bool dom_tick_headless_animation_frame_advance(double delta_seconds) {
    return dom_tick_headless_animation_frame_by(delta_seconds);
}

extern "C" bool dom_commit_headless_layout_checkpoint(void) {
    UiContext* uicon = _js_current_ui_context;
    DomDocument* doc = uicon && uicon->document
        ? uicon->document : _js_current_document;
    if (!uicon || !uicon->headless || dom_is_host_driven_loop() ||
        !doc || !doc->view_tree || !doc->view_tree->root) {
        return false;
    }
    // A one-shot DOM session has no native render loop, so task boundaries must
    // commit pending mutations and layout-only scroll requests.
    ScriptRunnerHostLayoutScope host_layout;
    return dom_flush_pending_document_layout(uicon, doc);
}

// keep the older entry point as a boundary wrapper: geometry readers must use
// the same mutation reconciliation checkpoint as the event loop.
JS_FORWARD_RETURN(bool, dom_commit_headless_layout, (void),
    dom_commit_headless_layout_checkpoint, ())

// ----------------------------------------------------------------------------
// Phase 3: live-range mutation envelopes — thin wrappers that bail when no
// per-document DocState (and thus no live ranges) is attached. All DOM
// mutation paths in this file route through these to keep boundary points
// in sync per WHATWG DOM §5.3.
// ----------------------------------------------------------------------------
JS_FORWARD_STATIC_EXPRESSION(DocState*, dom_current_state, (void),
    _js_current_document ? _js_current_document->state : nullptr)

static DocState* dom_testdriver_state() {
    if (!_js_current_document) return nullptr;
    if (!_js_current_document->state) {
        dom_engine_document_ensure_state(_js_current_document, "dom_testdriver_key");
    }
    return _js_current_document->state;
}

static float dom_item_to_float(Item value);

extern "C" Item dom_set_editing_behavior(Item behavior_item) {
    DocState* state = dom_testdriver_state();
    if (!state) return make_js_undefined();
    Item behavior_str = js_to_string(behavior_item);
    const char* behavior = fn_to_cstr(behavior_str);
    state_store_set_editing_behavior(state, behavior);
    return make_js_undefined();
}

static uint32_t dom_to_u32(Item value) {
    Item num = js_to_number(value);
    TypeId t = get_type_id(num);
    if (t == LMD_TYPE_INT) return (uint32_t)it2i(num);
    if (t == LMD_TYPE_INT64) return (uint32_t)it2l(num);
    if (t == LMD_TYPE_FLOAT) return (uint32_t)it2d(num);
    if (t == LMD_TYPE_BOOL) return it2b(num) ? 1u : 0u;
    return 0;
}

static int dom_testdriver_platform_key(uint32_t key) {
    // WebDriver private-use key values are not Radiant's platform key codes.
    switch (key) {
    case 0xE003: return RDT_KEY_BACKSPACE;
    case 0xE006:
    case 0xE007: return RDT_KEY_ENTER;
    case 0xE00E: return RDT_KEY_PAGE_UP;
    case 0xE00F: return RDT_KEY_PAGE_DOWN;
    case 0xE010: return RDT_KEY_END;
    case 0xE011: return RDT_KEY_HOME;
    case 0xE012: return RDT_KEY_LEFT;
    case 0xE013: return RDT_KEY_UP;
    case 0xE014: return RDT_KEY_RIGHT;
    case 0xE015: return RDT_KEY_DOWN;
    case 0xE017: return RDT_KEY_DELETE;
    default: return (int)key; // INT_CAST_OK: platform key enum stores code points.
    }
}

static Item dom_testdriver_key_event(bool pressed, Item key_item,
                                  Item shift_item,
                                  Item ctrl_item,
                                  Item alt_item,
                                  Item meta_item) {
    if (!_js_current_document) return (Item){.item = ITEM_FALSE};
    if (!dom_testdriver_state() || !_js_current_ui_context) {
        return (Item){.item = ITEM_FALSE};
    }
    dom_ensure_geometry_snapshot(_js_current_document);

    uint32_t wpt_key = dom_to_u32(key_item);
    int mods = 0;
    if (js_is_truthy(shift_item)) mods |= RDT_MOD_SHIFT;
    if (js_is_truthy(ctrl_item)) mods |= RDT_MOD_CTRL;
    if (js_is_truthy(alt_item)) mods |= RDT_MOD_ALT;
    if (js_is_truthy(meta_item)) mods |= RDT_MOD_SUPER;

    if (wpt_key >= 'a' && wpt_key <= 'z') {
        wpt_key -= ('a' - 'A');
    }
    RdtEvent event;
    memset(&event, 0, sizeof(event));
    event.key.type = pressed ? RDT_EVENT_KEY_DOWN : RDT_EVENT_KEY_UP;
    event.key.key = dom_testdriver_platform_key(wpt_key);
    event.key.mods = mods;
    // Testdriver input must traverse the public platform event path so the
    // same route snapshot, notifications, and DOM fallback serve tests/users.
    handle_event(_js_current_ui_context, _js_current_document, &event);
    return (Item){.item = ITEM_TRUE};
}

extern "C" Item dom_testdriver_key(Item key, Item shift, Item ctrl, Item alt, Item meta) {
    return dom_testdriver_key_event(true, key, shift, ctrl, alt, meta);
}

extern "C" Item dom_testdriver_key_up(Item key, Item shift, Item ctrl, Item alt, Item meta) {
    return dom_testdriver_key_event(false, key, shift, ctrl, alt, meta);
}

extern "C" Item dom_testdriver_pointer(Item type_item, Item x_item, Item y_item, Item button_item) {
    if (!_js_current_document || !_js_current_ui_context || !dom_testdriver_state())
        return (Item){.item = ITEM_FALSE};
    RootFrame roots(4);
    Rooted<Item> type(roots, type_item), x(roots, x_item), y(roots, y_item), button(roots, button_item);
    const char* name = fn_to_cstr(type.get());
    EventType event_type = name && strcmp(name, "pointerMove") == 0 ? RDT_EVENT_MOUSE_MOVE :
        name && strcmp(name, "pointerDown") == 0 ? RDT_EVENT_MOUSE_DOWN :
        name && strcmp(name, "pointerUp") == 0 ? RDT_EVENT_MOUSE_UP : RDT_EVENT_NIL;
    if (event_type == RDT_EVENT_NIL) return (Item){.item = ITEM_FALSE};
    dom_ensure_geometry_snapshot(_js_current_document);
    RdtEvent event = {};
    event.mouse_button.type = event_type;
    event.mouse_button.x = dom_item_to_float(x.get());
    event.mouse_button.y = dom_item_to_float(y.get());
    event.mouse_button.button = (uint8_t)dom_to_u32(button.get());
    event.mouse_button.clicks = 1;
    handle_event(_js_current_ui_context, _js_current_document, &event);
    return (Item){.item = ITEM_TRUE};
}

extern "C" Item dom_testdriver_scroll(Item x_item, Item y_item,
                                        Item delta_x_item, Item delta_y_item) {
    if (!_js_current_document || !_js_current_ui_context || !dom_testdriver_state()) {
        return (Item){.item = ITEM_FALSE};
    }
    RdtEvent event = {};
    event.scroll.type = RDT_EVENT_SCROLL;
    event.scroll.x = dom_item_to_float(x_item);
    event.scroll.y = dom_item_to_float(y_item);
    // WebDriver uses CSS-pixel deltas; the platform event uses scroll steps.
    event.scroll.xoffset = -dom_item_to_float(delta_x_item) / RDT_WHEEL_PIXEL_STEP;
    event.scroll.yoffset = -dom_item_to_float(delta_y_item) / RDT_WHEEL_PIXEL_STEP;
    handle_event(_js_current_ui_context, _js_current_document, &event);
    return (Item){.item = ITEM_TRUE};
}

extern "C" Item dom_testdriver_touch(Item target_item, Item type_item,
                                       Item x_item, Item y_item) {
    if (!_js_current_document || !_js_current_ui_context || !dom_testdriver_state()) {
        return (Item){.item = ITEM_FALSE};
    }
    RootFrame roots(4);
    Rooted<Item> target_root(roots, target_item);
    Rooted<Item> type_root(roots, type_item);
    Rooted<Item> x_root(roots, x_item);
    Rooted<Item> y_root(roots, y_item);
    DomElement* target = (DomElement*)dom_unwrap_element(target_root.get());
    const char* type = fn_to_cstr(type_root.get());
    if (!target || !type ||
        (strcmp(type, "touchstart") != 0 && strcmp(type, "touchmove") != 0 &&
         strcmp(type, "touchend") != 0 && strcmp(type, "touchcancel") != 0)) {
        return (Item){.item = ITEM_FALSE};
    }
    bool is_active = strcmp(type, "touchend") != 0 &&
                     strcmp(type, "touchcancel") != 0;
    float x = dom_item_to_float(x_root.get());
    float y = dom_item_to_float(y_root.get());
    dom_engine_dispatch_touch(_js_current_ui_context,
        static_cast<View*>(target), type, x, y, 0, is_active, -1.0);
    return (Item){.item = ITEM_TRUE};
}

static bool dom_node_contains(DomNode* ancestor, DomNode* node) {
    return view_geometry_dom_is_descendant(node, ancestor, true);
}

static Item dom_insertion_ancestor_error() {
    return dom_raise_named("HierarchyRequestError",
                           "The new child contains the parent.");
}

static bool dom_node_is_connected(DomNode* node) {
    if (!node) return false;
    DomDocument* doc = nullptr;
    if (node->is_element() && node->as_element())
        doc = node->as_element()->doc;
    if (!doc) {
        for (DomNode* cur = node->parent; cur; cur = cur->parent) {
            if (cur->is_element() && cur->as_element() && cur->as_element()->doc) {
                doc = cur->as_element()->doc;
                break;
            }
        }
    }
    if (!doc) doc = _js_current_document;
    return doc && dom_shadow_including_contains(doc->root, node);
}

typedef void (*DomShadowElementVisit)(DomElement* element, void* context);

static bool dom_has_inert_template_owner(const DomNode* node) {
    for (; node; node = dom_shadow_including_parent(node)) {
        const DomElement* element = node->as_element();
        if (element && (element->template_content_host() ||
                (element->rare_ext && element->rare_ext->detached_template_owner))) return true;
    }
    return false;
}

static void dom_mark_detached_template_owner(DomElement* element) {
    if (DomStyleRareExt* state = element->ensure_rare_ext()) state->detached_template_owner = true;
}

static void dom_clear_detached_template_owner(DomNode* node) {
    DomElement* element = node ? node->as_element() : nullptr;
    if (element && element->rare_ext) element->rare_ext->detached_template_owner = false;
}

static void dom_walk_shadow_including_elements(DomNode* root, DomShadowElementVisit visit,
                                              void* context) {
    for (DomNode* node = root; node; node = dom_source_next_in_tree(root, node)) {
        DomElement* element = node->as_element();
        if (!element) continue;
        visit(element, context);
        if (DomElement* shadow = element->shadow_root_element())
            dom_walk_shadow_including_elements(shadow, visit, context);
    }
}

extern "C" Item dom_custom_element_upgrade_candidates(Item root) {
    JS_ROOTS(roots, owner, root, candidates, ItemNull);
    DomNode* node = (DomNode*)dom_unwrap_element(owner.get());
    if (!node) return dom_raise_type_error("CustomElementRegistry.upgrade requires a Node");
    if (!_js_current_document || dom_node_ancestor_document(node) != _js_current_document ||
            dom_has_inert_template_owner(node)) return ItemNull;
    candidates.set(js_array_new(0));
    DomNodeValidationScope owners(_js_current_document);
    // Keep the original candidates rooted before constructor reentrancy can change the tree.
    dom_walk_shadow_including_elements(node, [](DomElement* element, void* context) {
        const char* name = element->local_name();
        if (!name || !strchr(name, '-') ||
                strcmp(dom_element_namespace_uri(element), "http://www.w3.org/1999/xhtml") != 0 ||
                dom_realm_custom_element_prototype(name).item == ITEM_NULL) return;
        js_array_push(static_cast<Rooted<Item>*>(context)->get(), dom_wrap_element(element));
    }, &candidates);
    return candidates.get();
}

enum DomPopoverCloseFlags : unsigned {
    DOM_POPOVER_CLOSE_EVENTS = 1u << 0,
    DOM_POPOVER_CLOSE_RESTORE_FOCUS = 1u << 1,
    DOM_POPOVER_CLOSE_THROW = 1u << 2,
    DOM_POPOVER_CLOSE_REMOVED_ATTRIBUTE = 1u << 3,
};

static Item dom_hide_popover(DomElement* element, DomElement* source, unsigned flags);

static void dom_remove_popup_visibility(DomElement* element, void*) {
    if (!element->rare_ext) return;
    bool was_modal = element->is_dialog_modal();
    // Removing a popup silently clears live visibility before adoption or reinsertion.
    if (element->is_popover_open())
        dom_hide_popover(element, nullptr, DOM_POPOVER_CLOSE_REMOVED_ATTRIBUTE);
    dom_top_layer_remove(element);
    element->rare_ext->dialog_modal = false;
    element->rare_ext->dialog_previous_focus = {};
    if (was_modal && element->doc) dom_recheck_focus_in(element->doc->root);
}

static void dom_node_iterators_pre_remove(DomNode* child);

static inline void dom_pre_remove(DomNode* child, bool record_mutation = true,
                                  bool release_external = true) {
    if (child && dom_node_is_connected(child)) {
        dom_walk_shadow_including_elements(child, dom_remove_popup_visibility, nullptr);
        dom_note_selected_content_mutation(child, false);
        dom_custom_element_tree_changed(child, false);
    } else if (child && child->as_element() && dom_has_inert_template_owner(child)) {
        // Removal preserves the template registry association of the detached subtree.
        dom_mark_detached_template_owner(child->as_element());
    }
    dom_node_iterators_pre_remove(child);
    DocState* st = dom_state_for_nodes(child, child ? child->parent : nullptr);
    radiant_dom_pre_remove_state(st, child);
    if (child && js_document_active_element &&
        dom_node_contains(child, (DomNode*)js_document_active_element)) {
        js_document_active_element = nullptr;
    }
    // A same-document move keeps the node's embedded browsing context and
    // media handles alive while its DOM parent changes.
    if (release_external) view_pool_release_detached_subtree(child);
    if (record_mutation) {
        dom_record_mutation_detail(DOM_JS_MUTATION_CHILD_REMOVE, child,
                                      child ? child->parent : nullptr, 0);
    }
}

static void dom_pre_remove_for_move(DomElement* parent, DomNode* child) {
    if (!parent || !child || !child->parent) return;
    bool same_document = parent->doc &&
        dom_node_ancestor_document(child->parent) == parent->doc;
    dom_pre_remove(child, true, !same_document);
}

static bool dom_remove_and_update_slots(DomElement* parent, DomNode* child,
    bool (*remove)(DomElement*, DomNode*)) {
    if (!parent || !child) return false;
    DomDocument* doc = parent->doc;
    bool frames_changed = js_active_runtime_state && doc == _js_main_document &&
        dom_node_is_connected(parent) && dom_subtree_has_frames(child);
    DomNodeRef detached_slot_tree = {};
    if (doc && doc->js.has_shadow_roots && child->is_element() && dom_shadow_root(parent)) {
        // A removed subtree may contain slots whose previous assignment must clear.
        DomNodeRef ref = dom_node_ref(child);
        if (dom_node_pin(doc, ref, DOM_NODE_PIN_RECONCILE)) detached_slot_tree = ref;
    }
    bool removed = remove(parent, child);
    if (removed) {
        dom_slots_after_child_change(parent);
        if (DomNode* detached = detached_slot_tree.address)
            dom_update_slots_in_tree(detached);
        if (frames_changed) dom_install_window_frames_global();
    }
    if (detached_slot_tree.address) dom_node_unpin(doc, detached_slot_tree, DOM_NODE_PIN_RECONCILE);
    return removed;
}

static bool dom_remove_linked_child(DomElement* parent, DomNode* child) {
    return parent->DomNode::remove_child(child);
}

static bool dom_detach_dom_node(DomNode* node, bool notify_removal = true) {
    if (!node || !node->parent) return true;
    if (notify_removal) dom_pre_remove(node);
    DomNode* old_parent = node->parent;
    if (!old_parent->is_element()) return old_parent->remove_child(node);
    return dom_remove_and_update_slots(old_parent->as_element(), node, dom_remove_linked_child);
}

static void dom_pre_remove_if_attached(DomNode* node) {
    if (node && node->parent) dom_pre_remove(node);
}

static inline void dom_post_insert(DomNode* parent, DomNode* node,
                                   bool record_mutation = true) {
    // Once inserted, the new ancestors determine the registry association.
    dom_clear_detached_template_owner(node);
    DocState* st = dom_state_for_nodes(node, parent);
    if (st && parent && node) dom_mutation_post_insert(st, parent, node);
    DomDocument* document = dom_mutation_document(node, parent);
    if (document) dom_document_process_metadata_insertion(document, node);
    if (parent) dom_slots_after_child_change(parent->as_element());
    if (js_active_runtime_state && node && node->is_element() &&
        node->as_element()->doc == _js_main_document) {
        // Named Window properties follow insertion, not later script entry.
        dom_register_named_elements(node->as_element());
    }
    if (record_mutation) {
        dom_record_mutation_detail(DOM_JS_MUTATION_CHILD_INSERT, node, parent, 0);
    }
    if (node && dom_node_is_connected(node)) {
        // indexed Window access must see inserted frames before scripts or connection callbacks run.
        if (js_active_runtime_state && document == _js_main_document && dom_subtree_has_frames(node))
            dom_install_window_frames_global();
        if (document && document->js.prepare_inline_script) {
            dom_enqueue_script_reaction(document, parent);
            dom_enqueue_connected_script_tree(document, node);
        }
        dom_note_selected_content_mutation(node, true);
        dom_custom_element_tree_changed(node, true);
    }
}

enum DomCustomElementTreeAction { DOM_CUSTOM_UPGRADE, DOM_CUSTOM_CONNECT, DOM_CUSTOM_DISCONNECT };

static Item dom_custom_element_visit_tree(DomNode* node, DomCustomElementTreeAction action) {
    if (!node) return ItemNull;
    if (!dom_realm_active() || !node->is_element()) return dom_wrap_element(node);
    RootFrame roots(3);
    Rooted<Item> owner(roots, dom_wrap_element(node));
    Rooted<Item> child_owner(roots, ItemNull);
    Rooted<Item> next_owner(roots, ItemNull);
    DomElement* element = node->as_element();
    if (element->tag_name() && strchr(element->tag_name(), '-')) {
        if (action == DOM_CUSTOM_UPGRADE) {
            Item result = dom_realm_custom_element_upgrade(owner.get());
            if (item_is_error(result)) return result;
        } else dom_realm_custom_element_connection(owner.get(), action == DOM_CUSTOM_CONNECT);
    }
    // template contents are inert; importing/inserting them upgrades their nodes.
    if (element->tag_name() && !strcmp(element->tag_name(), "template")) return owner.get();
    // anonymous layout boxes have no DOM identity and cannot own reactions.
    for (DomNode* child = dom_source_child(element, true); child;) {
        DomNode* next = dom_source_sibling(child, true);
        child_owner.set(dom_wrap_element(child));
        // constructors may detach siblings and collect before traversal resumes.
        next_owner.set(next ? dom_wrap_element(next) : ItemNull);
        Item result = dom_custom_element_visit_tree(child, action);
        if (item_is_error(result)) return result;
        child = next;
    }
    return owner.get();
}

extern "C" void dom_custom_element_tree_changed(void* node_ptr, bool connected) {
    if (!dom_realm_active()) return;
    DomNode* node = (DomNode*)node_ptr;
    // wrapping a subtree shares ownership checks across its descendants.
    DomNodeValidationScope owners(node ? node->doc.get() : nullptr);
    dom_custom_element_visit_tree(node, connected ? DOM_CUSTOM_CONNECT : DOM_CUSTOM_DISCONNECT);
}

extern "C" void* dom_visible_child(void* element, bool first) {
    return dom_source_child((DomElement*)element, first);
}

extern "C" void* dom_visible_sibling(void* native_node, bool forward) {
    return dom_source_sibling((DomNode*)native_node, forward);
}

JS_FORWARD_STATIC_RETURN(DomNode*, dom_next_script_visible_sibling,
    (DomNode* node), (DomNode*)dom_visible_sibling, (node, true))
JS_FORWARD_STATIC_RETURN(DomNode*, dom_prev_script_visible_sibling,
    (DomNode* node), (DomNode*)dom_visible_sibling, (node, false))
JS_FORWARD_STATIC_RETURN(DomNode*, dom_first_script_visible_child,
    (DomElement* elem), (DomNode*)dom_visible_child, (elem, true))
JS_FORWARD_STATIC_RETURN(DomNode*, dom_last_script_visible_child,
    (DomElement* elem), (DomNode*)dom_visible_child, (elem, false))

static int64_t dom_to_integer_or_zero(Item value) {
    Item num = js_to_number(value);
    TypeId t = get_type_id(num);
    double d = 0.0;
    if (t == LMD_TYPE_INT) d = (double)it2i(num);
    else if (t == LMD_TYPE_INT64) d = (double)it2l(num);
    else if (t == LMD_TYPE_FLOAT) d = it2d(num);
    else if (t == LMD_TYPE_BOOL) d = it2b(num) ? 1.0 : 0.0;
    if (d != d || d == 0.0) return 0;
    if (d >= (double)INT64_MAX) return INT64_MAX;
    if (d <= (double)INT64_MIN) return INT64_MIN;
    return (int64_t)d;
}

static Item dom_throw_index_size_error(const char* message) {
    Item name = js_name_item("IndexSizeError");
    Item msg = js_name_item(
        message ? message : "The index is not in the allowed range.");
    return dom_raise(name, msg);
}

static Item dom_replace_text_data(DomText* text_node, uint32_t offset,
                                     uint32_t count, Item replacement) {
    if (!text_node) return js_status_ok();
    JS_RETURN_IF_ERROR(replacement);
    RootFrame roots(1);
    Rooted<Item> rooted_replacement(roots, replacement);
    const String* text = rooted_replacement.get().get_safe_string();
    const char* repl_chars = text ? text->chars : "";
    size_t repl_len = text ? text->len : 0;

    uint32_t old_u16_len = dom_text_utf16_length(text_node);
    if (offset > old_u16_len) {
        return dom_throw_index_size_error("The offset is larger than the CharacterData length.");
    }
    uint32_t available = old_u16_len - offset;
    if (count > available) count = available;

    uint32_t repl_u16_len = (uint32_t)utf8_to_utf16_length(repl_chars, repl_len);
    // replacing a detached node's owned payload can free it before observers run.
    size_t old_text_length = text_node->length;
    char* old_text = mem_dup_n(text_node->text ? text_node->text : "", old_text_length, MEM_CAT_DOM);
    if (!old_text) return js_status_ok();
    DocState* state = dom_state_for_nodes(
        (DomNode*)text_node, text_node->parent);
    if (!dom_text_replace_data_contents(state, text_node, offset, count,
                                        repl_chars, repl_len, repl_u16_len,
                                        dom_node_ancestor_document(text_node))) {
        mem_free(old_text);
        return js_status_ok();
    }
    dom_record_mutation_detail(DOM_JS_MUTATION_TEXT, (DomNode*)text_node,
                                  text_node->parent, 0);
    dom_notify_mutation_detail_n(DOM_JS_MUTATION_TEXT, text_node,
                                 text_node->parent, nullptr, old_text, old_text_length);
    mem_free(old_text);
    log_debug("dom_replace_text_data: offset=%u count=%u replacement_u16=%u",
              offset, count, repl_u16_len);
    return js_status_ok();
}

/**
 * Reset JS DOM state for batch mode. Clears cached document proxy and
 * document pointer so next file starts fresh.
 */
static void expando_reset(); // forward declaration
static void reset_dom_wrapper_cache(); // forward declaration
static void reset_foreign_document_cache(); // forward declaration
static void reset_pending_iframe_loads();
// Phase 6E: text-control helpers are shared with Radiant event/render paths
// (radiant/event.hpp is already included at the top of this file).
#define tc_is_text_control_elem(e)      tc_is_text_control(e)

extern "C" void* dom_current_active_text_control(void) {
    DocState* state = dom_current_state();
    if (state) {
        View* focused = focus_get(state);
        if (focused && focused->is_element()) {
            DomElement* elem = ((DomNode*)focused)->as_element();
            if (tc_is_text_control_elem(elem)) return elem;
        }
        DomElement* elem = tc_get_active_element(state);
        if (elem && tc_is_text_control_elem(elem)) return elem;
        elem = tc_get_last_focused_text_control(state);
        if (elem && tc_is_text_control_elem(elem)) return elem;
    }
    if (js_document_active_element &&
        (!_js_current_document || js_document_active_element->doc == _js_current_document) &&
        tc_is_text_control_elem(js_document_active_element)) {
        return js_document_active_element;
    }
    return nullptr;
}

extern "C" void dom_batch_reset() {
    // Lambda DOM imports use the same weak native cache without a JS capsule.
    reset_dom_wrapper_cache();
    // Transient document teardown releases its EvalContext before generic host
    // cleanup reaches here; no context-owned DOM cache may be touched then.
    if (!js_active_runtime_state) return;
    DocState* state = dom_current_state();
    dom_selection_reset();
    reset_pending_iframe_loads();
    expando_reset();
    js_document_default_view = (Item){.item = ITEM_NULL};
    js_document_title_value = (Item){.item = ITEM_NULL};
    js_document_design_mode = false;
    js_document_active_element = nullptr;
    js_document_fonts_value = (Item){.item = ITEM_NULL};
    dom_web_animation_wrappers = ItemNull;
    dom_web_animation_private_name = ItemNull;
    js_runtime_state.dom.shadow_root_private_name = nullptr;
    js_runtime_state.dom.web_animation_sequence = 0;
    js_runtime_state.dom.media_play_requests = ItemNull;
    js_runtime_state.dom.media_poll_function = ItemNull;
    js_runtime_state.dom.media_poll_timer = ItemNull;
    js_runtime_state.dom.media_poll_running = false;
    js_runtime_state.dom.node_iterators = ItemNull;
    _js_current_document = nullptr;
    dom_events_reset();
    js_xhr_reset();
    dom_storage_reset();
    dom_match_media_reset();
    dom_observers_reset();
    reset_foreign_document_cache();
    tc_reset_focus_state(state);
}

extern "C" void dom_shutdown() {
    // drop only this evaluator's native weak slots before its heap retires.
    reset_dom_wrapper_cache();
    // See dom_batch_reset: a detached host has no valid DOM cache owner.
    if (!js_active_runtime_state) return;
    reset_pending_iframe_loads();
    expando_reset();
    dom_events_reset();
    js_xhr_reset();
    dom_storage_reset();
    dom_match_media_reset();
    dom_observers_reset();
    reset_foreign_document_cache();
    dom_web_animation_wrappers = ItemNull;
    dom_web_animation_private_name = ItemNull;
    js_runtime_state.dom.shadow_root_private_name = nullptr;
    js_runtime_state.dom.web_animation_sequence = 0;
    js_runtime_state.dom.media_play_requests = ItemNull;
    js_runtime_state.dom.media_poll_function = ItemNull;
    js_runtime_state.dom.media_poll_timer = ItemNull;
    js_runtime_state.dom.media_poll_running = false;
    _js_current_document = nullptr;
    _js_main_document = nullptr;
}

extern "C" bool dom_evaluate_media_query(const char* query) {
    if (!query || !_js_current_document || !_js_current_ui_context) return false;
    CssEngine* engine = (CssEngine*)_js_current_document->services.cached_css_engine;
    if (!engine) return false;
    // matchMedia and @media must share one evaluator and the same live
    // viewport; otherwise JS and cascade disagree after a surface resize.
    css_engine_set_viewport(engine,
        (double)_js_current_ui_context->viewport_width,
        (double)_js_current_ui_context->viewport_height);
    return css_evaluate_media_query(engine, query);
}

// ============================================================================
// DOM Expando Properties
// Allows arbitrary JS values to be stored on DOM elements, e.g.
//   element._myData = { ... }; let x = element._myData;
// DOM expandos live in the owning wrapper's traced virtual-container slot.
// ============================================================================

extern "C" Item radiant_dom_lookup_cached_node(void* dom_node);
extern "C" Item radiant_dom_wrap_node(void* dom_node);

typedef struct AttachedExpandoRoot {
    DomNode* node;
    DomDocument* doc;
    DomNodeRef ref;
    Item map;
} AttachedExpandoRoot;

typedef struct AttachedExpandoEntry {
    DomNode* key;
    AttachedExpandoRoot* root;
} AttachedExpandoEntry;

// Connected-node expando maps carry JS values independently of wrapper reach-
// ability. The root table belongs to the bound document realm, not the thread.
#define s_attached_expando_roots (js_runtime_state.dom_attached_expando_roots)

typedef TypedHashMap<AttachedExpandoEntry,
    HashMapPointerMemberKeyOps<AttachedExpandoEntry, &AttachedExpandoEntry::key>>
    AttachedExpandoMap;

static HashMap* attached_expando_table() {
    if (!js_active_runtime_state) return nullptr;
    if (!s_attached_expando_roots) {
        s_attached_expando_roots = AttachedExpandoMap::create(64);
    }
    return s_attached_expando_roots;
}

static AttachedExpandoRoot* attached_expando_find(DomNode* node) {
    if (!js_active_runtime_state) return nullptr;
    if (!s_attached_expando_roots || !node) return nullptr;
    AttachedExpandoEntry probe = {.key = node, .root = nullptr};
    const AttachedExpandoEntry* found = AttachedExpandoMap::get(
        s_attached_expando_roots, probe);
    return found ? found->root : nullptr;
}

static bool expando_node_is_attached(DomNode* node) {
    if (!node) return false;
    DomDocument* doc = dom_node_ancestor_document(node);
    // Hosts connect their shadow trees to the document without a source parent.
    return doc && dom_shadow_including_contains(doc->root, node);
}

static void attached_expando_root_add(DomNode* node, Item map,
                                      bool attachment_confirmed = false) {
    if (!node || get_type_id(map) != LMD_TYPE_MAP ||
            (!attachment_confirmed && !expando_node_is_attached(node))) return;
    DomDocument* doc = dom_node_ancestor_document(node);
    if (!doc) return;
    AttachedExpandoRoot* existing = attached_expando_find(node);
    if (existing) {
        existing->doc = doc;
        existing->ref = dom_node_ref(node);
        existing->map = map;
        return;
    }
    HashMap* table = attached_expando_table();
    if (!table) return;
    AttachedExpandoRoot* root = (AttachedExpandoRoot*)mem_calloc(
        1, sizeof(AttachedExpandoRoot), MEM_CAT_DOM);
    if (!root) return;
    root->node = node;
    root->doc = doc;
    root->ref = dom_node_ref(node);
    root->map = map;
    AttachedExpandoEntry entry = {.key = node, .root = root};
    AttachedExpandoMap::set(table, entry);
    if (!AttachedExpandoMap::get(table, entry)) {
        mem_free(root);
        return;
    }
    // Persistent root lifetime begins only after the owning table accepts the
    // entry; otherwise the failure path resembles an unsafe transient root.
    heap_register_gc_root(&root->map.item);
}

static void attached_expando_root_remove(DomNode* node) {
    AttachedExpandoRoot* root = attached_expando_find(node);
    if (!root) return;
    AttachedExpandoEntry probe = {.key = node, .root = nullptr};
    heap_unregister_gc_root(&root->map.item);
    AttachedExpandoMap::erase(s_attached_expando_roots, probe);
    mem_free(root);
}

static Item expando_wrapper(DomNode* node, bool create) {
    if (!node) return ItemNull;
    Item wrapper = radiant_dom_lookup_cached_node(node);
    if (virtual_container_from_item(wrapper)) return wrapper;
    if (!create) {
        if (!node->is_element() || !node->as_element()->doc ||
                node->as_element()->doc->js.doc_node != (void*)node) {
            return ItemNull;
        }
    }
    return radiant_dom_wrap_node(node);
}

static Item expando_get_map(DomNode* node) {
    Item wrapper = expando_wrapper(node, false);
    VirtualContainer* container = virtual_container_from_item(wrapper);
    if (container) {
        Item map = container->expando;
        if (get_type_id(map) == LMD_TYPE_MAP) return map;
    }
    AttachedExpandoRoot* attached = attached_expando_find(node);
    if (!attached || get_type_id(attached->map) != LMD_TYPE_MAP) return ItemNull;
    if (container) container->expando = attached->map;
    return attached->map;
}

static Item expando_get_or_create_map(DomNode* node) {
    RootFrame roots(2);
    Rooted<Item> wrapper_root(roots, expando_wrapper(node, true));
    VirtualContainer* container = virtual_container_from_item(wrapper_root.get());
    if (!container) return ItemNull;
    Item existing = container->expando;
    if (get_type_id(existing) == LMD_TYPE_MAP) {
        attached_expando_root_add(node, existing);
        return existing;
    }
    Rooted<Item> map_root(roots, js_new_object());
    container = virtual_container_from_item(wrapper_root.get());
    if (!container || get_type_id(map_root.get()) != LMD_TYPE_MAP) return ItemNull;
    // The wrapper's traced expando slot owns detached state. Connected nodes
    // additionally root the map until their native-tree detach transition.
    container->expando = map_root.get();
    attached_expando_root_add(node, map_root.get());
    return map_root.get();
}

extern "C" void dom_expando_attachment_changed(
        DomDocument*, DomNode* root, bool attached) {
    if (!js_active_runtime_state) return;
    if (!root) return;
    if (attached) {
        Item wrapper = expando_wrapper(root, false);
        VirtualContainer* container = virtual_container_from_item(wrapper);
        if (container) attached_expando_root_add(root, container->expando, true);
    } else {
        attached_expando_root_remove(root);
    }
    if (DomElement* element = root->as_element()) {
        for (DomNode* child = element->first_child; child; child = child->next_sibling) {
            dom_expando_attachment_changed(nullptr, child, attached);
        }
        if (DomElement* shadow = element->shadow_root_element())
            dom_expando_attachment_changed(nullptr, shadow, attached);
    }
}

static void expando_reset() {
    if (!js_active_runtime_state) return;
    if (!s_attached_expando_roots) return;
    size_t iter = 0;
    AttachedExpandoEntry* entry = nullptr;
    while (AttachedExpandoMap::next(s_attached_expando_roots, &iter, &entry)) {
        if (!entry->root) continue;
        heap_unregister_gc_root(&entry->root->map.item);
        mem_free(entry->root);
    }
    AttachedExpandoMap::destroy(s_attached_expando_roots);
    s_attached_expando_roots = nullptr;
}

#undef s_attached_expando_roots

static bool expando_map_has_key(Item exp_map, Item key) {
    if (get_type_id(exp_map) != LMD_TYPE_MAP || !exp_map.map) return false;
    if (get_type_id(key) != LMD_TYPE_STRING) return false;
    String* s = it2s(key);
    if (!s) return false;
    // Deleted expando entries leave shape tombstones behind; presence checks
    // must use the JS own-slot kernel, not raw shape lookup.
    // private names retain their identity; byte lookup cannot find a stamped
    // native subclass field even when its spelling matches the stored slot.
    JsShapeSlotStatus status = js_own_shape_slot_status_key(exp_map,
        key, nullptr, nullptr);
    return status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR;
}

static bool expando_get_property(DomNode* node, Item key, Item* out) {
    if (!node || !out) return false;
    Item exp_map = expando_get_map(node);
    if (!expando_map_has_key(exp_map, key)) return false;
    *out = dom_realm_get(exp_map, key);
    return true;
}

static void expando_set_property(DomNode* node, Item key, Item value) {
    if (!node) return;
    Item exp_map = expando_get_or_create_map(node);
    if (exp_map.item != ITEM_NULL) dom_realm_set(exp_map, key, value);
}
JS_FORWARD_STATIC_EXPRESSION(bool, expando_key_is_engine_internal, (const char* name, int name_len), (name && name_len >= 2 && name[0] == '_' && name[1] == '_'))

extern "C" bool dom_expando_has_property(Item obj, Item key) {
    DomNode* node = (DomNode*)dom_unwrap_element(obj);
    if (!node) return false;
    Item exp_map = expando_get_map(node);
    return expando_map_has_key(exp_map, key);
}

extern "C" Item dom_expando_get_own_property_descriptor(Item obj, Item key) {
    DomNode* node = (DomNode*)dom_unwrap_element(obj);
    if (!node) return make_js_undefined();
    Item exp_map = expando_get_map(node);
    if (!expando_map_has_key(exp_map, key)) return make_js_undefined();
    return dom_realm_own_property_descriptor(exp_map, key);
}

extern "C" Item dom_expando_delete_property(Item obj, Item key) {
    DomNode* node = (DomNode*)dom_unwrap_element(obj);
    if (!node) return (Item){.item = b2it(true)};
    Item exp_map = expando_get_map(node);
    if (!expando_map_has_key(exp_map, key)) return (Item){.item = b2it(true)};
    if (get_type_id(key) != LMD_TYPE_STRING) return (Item){.item = b2it(true)};
    String* key_str = it2s(key);
    if (!key_str) return (Item){.item = b2it(true)};
    // DOM expandos live in a side table, so ordinary wrapper-map delete cannot
    // see them; delete must tombstone the side-table map entry directly.
    bool deleted = js_ordinary_delete(exp_map, key_str->chars, (int)key_str->len);
    return (Item){.item = b2it(deleted)};
}

extern "C" Item dom_expando_own_property_names(Item obj) {
    DomNode* node = (DomNode*)dom_unwrap_element(obj);
    Item result = js_array_new(0);
    if (!node) return result;
    Item exp_map = expando_get_map(node);
    if (get_type_id(exp_map) != LMD_TYPE_MAP) return result;
    Item names = dom_realm_own_property_names(exp_map);
    if (get_type_id(names) != LMD_TYPE_ARRAY || !names.array) return result;
    for (int i = 0; i < names.array->length; i++) {
        Item key = names.array->items[i];
        if (get_type_id(key) != LMD_TYPE_STRING) continue;
        String* key_str = it2s(key);
        if (!key_str) continue;
        if (expando_key_is_engine_internal(key_str->chars, (int)key_str->len)) continue;
        js_array_push(result, key);
    }
    return result;
}

static bool dom_event_attr_name(const char* attr_name, char* prop_buf, size_t prop_buf_size) {
    if (!attr_name || !prop_buf || prop_buf_size == 0) return false;
    size_t len = strlen(attr_name);
    if (len < 3 || len >= prop_buf_size) return false;
    if ((attr_name[0] != 'o' && attr_name[0] != 'O') ||
        (attr_name[1] != 'n' && attr_name[1] != 'N')) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = attr_name[i];
        prop_buf[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 0x20) : c;
    }
    prop_buf[len] = '\0';
    return true;
}

static const char* const html_resource_event_properties[] = {"onload", "onerror"};

static bool dom_has_html_resource_event_property(DomElement* elem, const char* name) {
    for (const char* property : html_resource_event_properties) {
        if (strcmp(name, property) == 0) {
            const char* uri = dom_element_namespace_uri(elem);
            return uri && strcmp(uri, "http://www.w3.org/1999/xhtml") == 0;
        }
    }
    return false;
}

static bool dom_store_event_attr_handler(DomElement* elem, const char* name, Item handler) {
    RootFrame roots(2);
    Rooted<Item> callback(roots, handler), map(roots, ItemNull);
    // declared handlers read the listener slot directly, including after a descriptor setter call.
    if (!dom_has_html_resource_event_property(elem, name)) {
        map.set(expando_get_or_create_map(elem));
        if (map.get().item == ITEM_NULL) return false;
        dom_realm_set(map.get(), js_name_item(name), callback.get());
    }
    dom_event_handler_property_set_for_node(elem, name, (int)strlen(name), callback.get());
    return true;
}

static void dom_compile_event_attr_to_expando(DomElement* elem,
                                                 const char* attr_name,
                                                 const char* attr_value) {
    if (!elem || !attr_name || !attr_value) return;
    // an inline handler is script: none compiles in a scripting-disabled document (MQ11)
    if (elem->doc && elem->doc->scripting_disabled) return;

    char prop_name[64];
    if (!dom_event_attr_name(attr_name, prop_name, sizeof(prop_name))) return;

    Item args[2];
    args[0] = js_name_item("event");
    args[1] = js_name_item(attr_value);
    Item fn = js_new_function_from_string(args, 2);
    if (get_type_id(fn) != LMD_TYPE_FUNC) {
        log_error("dom_event_attr: failed to compile %s handler", prop_name);
        return;
    }

    // wrapper construction can compile inline handlers, so register by native node.
    dom_store_event_attr_handler(elem, prop_name, fn);
}

static void dom_initialize_event_attrs(DomElement* elem) {
    // D6.3.3: compiling an inline handler allocates a function and expando in
    // the current JS realm. A realm retained after script recovery may have no
    // live Input, so wrapper construction must defer this JS-only work.
    if (!elem || !dom_realm_active()) return;
    int attr_count = 0;
    const char** attr_names = elem->attribute_names(&attr_count);
    for (int i = 0; attr_names && i < attr_count; i++) {
        const char* name = attr_names[i];
        dom_compile_event_attr_to_expando(elem, name, elem->get_attribute(name));
    }
}

static void dom_clear_event_attr_expando(DomElement* elem, const char* attr_name) {
    if (!elem || !attr_name) return;

    char prop_name[64];
    if (!dom_event_attr_name(attr_name, prop_name, sizeof(prop_name))) return;

    dom_store_event_attr_handler(elem, prop_name, ItemNull);
}

extern "C" bool dom_set_event_handler_function(void* dom_elem,
                                                  const char* attr_name,
                                                  Item fn) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem || !attr_name || !dom_realm_is_callable(fn)) return false;

    char prop_name[64];
    if (!dom_event_attr_name(attr_name, prop_name, sizeof(prop_name))) return false;

    return dom_store_event_attr_handler(elem, prop_name, fn);
}

// ------------------------------------------------------------------
// HTML form-control IDL helpers (Phase 4 click activation).
// `checked` and `disabled` are boolean IDL attributes that must be
// returned as real booleans (assert_true requires `=== true`). The native
// input owns checkedness before attachment and through layout rebuilds.
// `disabled` is reflected directly to/from the `disabled` content
// attribute.
// ------------------------------------------------------------------

// Lowercase tag-name comparison helper. Returns true if elem->tag_name()
// case-insensitively matches `name`.
static inline bool _is_tag(DomElement* elem, const char* name) {
    return elem && elem->tag_name() && str_icmp_cstr(elem->tag_name(), name) == 0;
}

static bool dom_resolve_selector_pseudo_state(void* context,
                                                 DomElement* elem,
                                                 uint32_t pseudo_state) {
    DomDocument* doc = (DomDocument*)context;
    if (_is_tag(elem, "option") &&
        (pseudo_state == PSEUDO_STATE_CHECKED ||
         pseudo_state == PSEUDO_STATE_SELECTED)) {
        // Option selectedness is live IDL state, so attribute-only selector
        // matching makes option:checked stale after script changes .selected.
        return _get_selectedness(elem);
    }
    return state_resolve_selector_pseudo_state(
        doc ? doc->state : nullptr, elem, pseudo_state);
}

// the matcher lives in the caller's per-query pool (SelectorQueryScratch).
static SelectorMatcher* dom_create_selector_matcher(DomDocument* doc, Pool* pool) {
    if (!doc || !pool) return nullptr;
    SelectorMatcher* matcher = selector_matcher_create(pool);
    if (matcher) {
        selector_matcher_set_pseudo_state_resolver(
            matcher, dom_resolve_selector_pseudo_state, doc);
    }
    return matcher;
}

// native-module selector fast paths must share the DOM resolver so live form
// state, including option:checked, agrees with ordinary JS queries.
JS_FORWARD_RETURN(void*, dom_create_selector_matcher_bridge, (void* dom_doc, void* pool),
    dom_create_selector_matcher, ((DomDocument*)dom_doc, (Pool*)pool))

static bool dom_input_kind_has_range(RadiantInputValueKind kind) {
    return kind == RADIANT_INPUT_VALUE_NUMBER ||
        kind == RADIANT_INPUT_VALUE_RANGE ||
        kind == RADIANT_INPUT_VALUE_DATE ||
        kind == RADIANT_INPUT_VALUE_MONTH ||
        kind == RADIANT_INPUT_VALUE_WEEK ||
        kind == RADIANT_INPUT_VALUE_TIME ||
        kind == RADIANT_INPUT_VALUE_DATETIME_LOCAL;
}

static bool _is_checkbox_or_radio(DomElement* elem) {
    if (!_is_tag(elem, "input")) return false;
    const char* t = radiant_form_control_type(elem);
    return strcmp(t, "checkbox") == 0 || strcmp(t, "radio") == 0;
}

static DocState* _state_for_element(DomElement* elem) {
    if (elem && elem->doc && elem->doc->state) return elem->doc->state;
    // Static CSS matching runs before a JS realm is active; its element has
    // no DocState, and the context-local current-document macro needs a realm.
    return js_active_runtime_state ? dom_current_state() : nullptr;
}

static bool _get_checkedness(DomElement* elem) {
    return elem && elem->input_checkedness();
}

static void _set_checkedness(DomElement* elem, bool v) {
    DocState* state = _state_for_element(elem);
    form_control_set_checked(state, (View*)elem, v);
    // JS writes bypass native click dispatch, including its :checked invalidation.
    if (state) dom_engine_sync_pseudo_state((View*)elem, PSEUDO_STATE_CHECKED, v);
}

static bool dom_get_indeterminate(DomElement* element) {
    DocState* state = _state_for_element(element);
    if (state) return dom_engine_state_bool(state, element, STATE_INDETERMINATE);
    if (!js_active_runtime_state) return false;
    return dom_expando_flag_is(element, "__indeterminate");
}

static void dom_set_indeterminate(DomElement* element, bool value) {
    DocState* state = _state_for_element(element);
    if (!state && element->doc && js_active_runtime_state) {
        state = dom_engine_document_ensure_state(element->doc,
            "dom_set_indeterminate");
    }
    if (state) {
        state_set_bool(state, element, STATE_INDETERMINATE, value);
    } else {
        dom_expando_flag_set(element, "__indeterminate",
            (Item){.item = b2it(value)});
    }
    // The IDL state is independent of checkedness and changes :indeterminate.
    dom_engine_sync_pseudo_state((View*)element, PSEUDO_STATE_INDETERMINATE, value);
}

// Exposed for dom_events.cpp pre/post-click activation.
JS_FORWARD_RETURN(bool, dom_is_checkbox_or_radio, (void* dom_elem), _is_checkbox_or_radio, ((DomElement*)dom_elem))
JS_FORWARD_RETURN(bool, dom_get_checkedness, (void* dom_elem), _get_checkedness, ((DomElement*)dom_elem))
JS_FORWARD_VOID( dom_set_checkedness, (void* dom_elem, bool v), _set_checkedness, ((DomElement*)dom_elem, v))
extern "C" void dom_after_default_checked_set(void* dom_elem, bool checked) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem) return;
    bool dirty = dom_expando_flag_is(elem, "__chkDirty");
    // defaultChecked only syncs live checkedness before the user/API dirty flag.
    if (!dirty) _set_checkedness(elem, checked);
}
extern "C" void dom_set_checked_dirty(void* dom_elem, bool checked) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem) return;
    _set_checkedness(elem, checked);
    dom_expando_flag_set(elem, "__chkDirty", (Item){.item = b2it(true)});
}
JS_FORWARD_RETURN(const char*, dom_input_type_lower, (void* dom_elem), radiant_form_control_type, ((DomElement*)dom_elem))
extern "C" bool dom_is_disabled(void* dom_elem) {
    return form_control_is_html_disabled((DomElement*)dom_elem);
}

// Returns true when the element is "connected" to its owning document
// (HTML's "is connected" predicate). Walks the parent chain looking for
// the document's root element. Newly-created elements that haven't been
// inserted into the tree are not connected.
extern "C" bool dom_is_connected(void* dom_elem) {
    return dom_node_is_connected((DomNode*)dom_elem);
}

// ============================================================================
// Named element access on Window (HTML spec: named access on Window object)
// Walks DOM tree, registers elements with id as global properties
// ============================================================================

static void dom_initialize_event_attrs(DomElement* elem);
static __thread bool s_dom_event_attrs_initializing = false;

static void register_named_elements_recursive(DomElement* elem) {
    if (!elem) return;
    // Generated layout nodes are not script-visible DOM and can outlive a
    // source subtree; never expose their retained storage as Window globals.
    if (elem->is_synthetic()) return;

    if (js_ast_interpreter_requested() && !s_dom_event_attrs_initializing) {
        // The AST tier has no deferred MIR preamble pass; compile parsed inline
        // handlers while the document realm is active so later DOM events see
        // the same EventTarget properties as the MIR tier.
        // Dynamic Function rebinding re-enters dom_set_document, so guard only
        // this element's compilation rather than suppressing the whole walk.
        s_dom_event_attrs_initializing = true;
        dom_initialize_event_attrs(elem);
        s_dom_event_attrs_initializing = false;
    }

    if (elem->id && elem->id[0] != '\0') {
        // HTML named-property access on Window reflects the *current* element
        // with this id. Register when there is no own property yet, and also
        // refresh a stale auto-registered wrapper whose element was detached
        // (e.g. after `innerHTML` replaced the subtree). Do NOT clobber a
        // genuine user-assigned global, and keep the first connected element in
        // tree order when ids collide within the current document.
        bool do_register = true;
        if (dom_realm_has_own(elem->id)) {
            DomNode* exn = static_cast<DomNode*>(
                dom_unwrap_element(dom_realm_lookup(elem->id)));
            DomElement* ex = (exn && exn->is_element()) ? exn->as_element() : nullptr;
            if (!ex) {
                do_register = false;                          // user-assigned global
            } else if (ex == elem) {
                do_register = false;                          // already bound to this element
            } else if (dom_node_is_connected((DomNode*)ex)) {
                do_register = false;                          // a connected element already owns this id
            }
            // else: existing binding is a stale/detached wrapper → refresh it
        }
        if (do_register) {
            dom_realm_define(elem->id, dom_wrap_element(elem));
            log_debug("dom: registered element id='%s' on global object", elem->id);
        }
    }

    DomNode* child = elem->first_child;
    while (child) {
        if (child->is_element()) {
            register_named_elements_recursive(child->as_element());
        }
        child = child->next_sibling;
    }
}

void dom_register_named_elements(DomElement* root) {
    if (!root) return;
    for (const DomNode* node = root; node; node = dom_shadow_including_parent(node)) {
        const DomElement* element = node->as_element();
        if (element && element->template_content_host()) return;
    }
    register_named_elements_recursive(root);
}

static DomDocument* js_document_proxy_doc_from_item(Item item);

// ============================================================================
// DOM Context Management
// ============================================================================

extern "C" void dom_set_document(void* dom_doc) {
    // Host teardown may notify after the document Runtime has released its
    // capsule. There is then no JS realm whose DOM bindings may be changed.
    if (!js_active_runtime_state) return;
    // Script-fault recovery clears transient, heap-bound JS state. Rebinding
    // DOM globals must restore the active realm's Input before allocating
    // named-element and interface properties.
    if (!js_runtime_state_ensure_input((EvalContext*)context)) {
        log_error("dom_set_document: could not restore the active JS Input");
        return;
    }
    DomDocument* doc = (DomDocument*)dom_doc;
    if (_js_current_document == doc && _js_main_document == doc) {
        // Script execution and host turns rebind their owning document. The
        // realm setup below is already complete for this context; rescanning a
        // large tree here makes every script pay for every element ID again.
        return;
    }
    _js_current_document = doc;
    _js_main_document = doc;
    if (dom_doc) {
        // document binding creates Radiant-owned wrappers before the first JS
        // DOM property read; lazy module activation must therefore complete at
        // this boundary or radiant_host_api remains null during bootstrap.
        const JubeModuleDef* radiant = jube_find_static_module("radiant");
        if (!radiant || !jube_activate_module(radiant)) {
            log_error("dom_set_document: failed to activate radiant module");
            return;
        }
        dom_doc_mark_has_browsing_context(dom_doc);
        // Batch-mode page scripts enter a fresh JS realm after document load;
        // rebind XHR to the retained document URL instead of leaving relative
        // requests with the reset batch's empty base.
        Url* resource_base = dom_document_resolve_url(doc);
        js_xhr_set_base_url(resource_base ? url_get_href(resource_base) : nullptr);
        if (resource_base) url_destroy(resource_base);
        if (doc->document_pool) {
            css_property_system_init(doc->document_pool);
        }
        // populate global object with element IDs (browser-like named access on Window)
        if (doc->root) {
            dom_register_named_elements(doc->root);
        }
        // install window.getSelection() global
        dom_selection_install_globals();
        dom_install_window_frames_global();
        dom_install_window_dialog_globals();
        dom_install_window_computed_style_global();
        dom_install_window_font_global();
        dom_install_window_scroll_globals();
        dom_install_custom_elements_global();
        // install FormData constructor
        extern void js_formdata_install_globals(void);
        js_formdata_install_globals();
        // F-1: install collection interface globals (HTMLCollection,
        // NodeList, RadioNodeList, HTMLFormControlsCollection,
        // HTMLOptionsCollection) so existence and instanceof checks work.
        extern void dom_install_collection_globals(void);
        dom_install_collection_globals();
        // Element.animate and the public Web Animations constructors must
        // build the same DOM-owned animation state.
        dom_install_web_animation_globals();
        // Image reuses the HTMLImageElement interface installed above.
        dom_install_image_constructor();
        // F-5: install HTMLOptionElement Option() constructor.
        extern void dom_install_option_constructor(void);
        dom_install_option_constructor();
        dom_install_dom_parser_global();
        dom_install_xml_serializer_global();
        dom_storage_bind_document();
        js_history_install_globals();
        dom_install_testdriver_globals();
        dom_initialize_selected_content(doc);
    }
    log_debug("dom_set_document: set document=%p", dom_doc);
}

// host setup may query before it has bound a document Runtime. There is no
// ambient document to borrow in that phase; normal DOM execution binds the
// owning EvalContext before accessing this context-local pointer.
JS_FORWARD_EXPRESSION(void*, dom_get_document, (void),
    js_active_runtime_state ? (void*)_js_current_document : nullptr)

extern "C" void* dom_document_swap_current_script(void* document,
                                                    void* script_element) {
    DomDocument* doc = (DomDocument*)document;
    if (!doc) return nullptr;
    DomElement* previous = doc->js.current_script;
    doc->js.current_script = (DomElement*)script_element;
    return previous;
}

extern "C" void dom_set_ui_context(void* ui_context) {
    if (!js_active_runtime_state) return;
    _js_current_ui_context = (UiContext*)ui_context;
    dom_provider_call(dom_style_engine_ops(), &DomStyleEngineOps::set_used_value_sync,
        ui_context ? dom_ensure_geometry_snapshot : nullptr);
    dom_storage_bind_document();
}

JS_FORWARD_EXPRESSION(void*, dom_get_ui_context, (void),
    js_active_runtime_state ? (void*)_js_current_ui_context : nullptr)

// ============================================================================
// Document-as-Node stub
// (Lazy DomElement with tag "#document" so JS Range/Selection APIs can
// accept `document` (or a foreign-doc wrapper) as a container.)
// ============================================================================

static Item lookup_foreign_doc_wrapper(DomDocument* doc); // fwd decl

// Resolve the DomDocument behind an Item, whether it is a node wrapper or the
// document proxy. Callers that need a document (node creation, parsing) should
// accept both spellings, since `owner_document` hands back the proxy (ESO93).
extern "C" void* dom_document_from_item(Item item) {
    DomNode* node = (DomNode*)dom_unwrap_element(item);
    // Only elements carry the document pointer, so a character-data node is
    // resolved through its nearest element ancestor.
    for (DomNode* n = node; n; n = n->parent) {
        if (n->is_element()) return ((DomElement*)n)->doc;
    }
    return node ? nullptr : js_document_proxy_doc_from_item(item);
}

extern "C" void* dom_get_or_create_doc_node(void* doc_v) {
    DomDocument* doc = (DomDocument*)doc_v;
    if (!doc) return nullptr;
    if (doc->js.doc_node) return doc->js.doc_node;
    // build a DomElement with tag "#document". first_child is set to doc->root
    // so dom_node_boundary_length(stub) returns child count of the document
    // (e.g. 1 for HTML docs without doctype, 2 with doctype).
    MarkBuilder builder(doc->input);
    Item e_item = builder.element("#document").final();
    Element* elmt = e_item.element;
    DomElement* stub = dom_element_create(doc, "#document", elmt);
    if (!stub) return nullptr;
    // Synthesize a leading DOCTYPE child so that document.childNodes "length"
    // (per dom_node_boundary_length) is 2 — matching how WPT tests assume HTML
    // documents have <!DOCTYPE> + html as their two top-level children.
    DomComment* dt = nullptr;
    if (doc->js.implicit_doctype) {
        Item dt_item = builder.element("!DOCTYPE").text("html").final();
        dt = dom_comment_create_detached(dt_item.element, doc);
    }
    DomNode* head_node = nullptr;
    DomNode* tail_node = nullptr;
    if (dt) {
        head_node = (DomNode*)dt;
        tail_node = (DomNode*)dt;
        ((DomNode*)dt)->parent = lam::up((DomNode*)stub);
    }
    if (doc->root) {
        if (tail_node) {
            // Forward link only — do NOT set root->prev_sibling, since other
            // radiant code walks prev_sibling without checking parent and
            // could be affected. Only forward traversals (used by
            // dom_node_boundary_length and compareDocumentPosition for the
            // stub) need the link.
            tail_node->next_sibling = lam::own((DomNode*)doc->root);
        } else {
            head_node = (DomNode*)doc->root;
        }
        // Treat the stub as document root's parent (DOM semantics: the
        // document IS the parent of the documentElement). Only set when
        // currently null so we don't override real tree relationships.
        if (!((DomNode*)doc->root)->parent) {
            ((DomNode*)doc->root)->parent = lam::up((DomNode*)stub);
        }
        DomNode* c = (DomNode*)doc->root;
        while (c->next_sibling) c = c->next_sibling;
        tail_node = c;
    }
    ((DomElement*)stub)->first_child = lam::own(head_node);
    ((DomElement*)stub)->last_child  = lam::up(tail_node);
    doc->js.doc_node = stub;
    return stub;
}

// Returns the document proxy / foreign-doc wrapper for the given DomDocument*,
// or ItemNull if none is registered.
static Item doc_to_proxy_item(DomDocument* doc) {
    if (!doc) return ItemNull;
    // A foreign document keeps its own wrapper; every other document is its
    // #document node's wrapper (ESO102). Asking for the foreign one first makes
    // this independent of whether a JS realm has bound a main document, which a
    // Lambda-only script never does.
    Item foreign = lookup_foreign_doc_wrapper(doc);
    if (foreign.item != ITEM_NULL) return foreign;
    void* node = dom_get_or_create_doc_node(doc);
    return node ? radiant_dom_wrap_node(node) : ItemNull;
}
JS_FORWARD_ITEM(dom_document_proxy_for_doc_bridge, (void* doc_v), doc_to_proxy_item, ((DomDocument*)doc_v))

// ============================================================================
// DOM Wrapping / Unwrapping
// ============================================================================

extern "C" void dom_engine_reset_wrapper_cache(void);
static void reset_dom_wrapper_cache() {
    dom_cssom_release_context();
    dom_engine_reset_wrapper_cache();
}

extern "C" void dom_initialize_node_wrapper(void* dom_elem) {
    DomNode* node = (DomNode*)dom_elem;
    if (!node || !node->is_element()) return;
    if (!s_dom_event_attrs_initializing) {
        dom_initialize_event_attrs(node->as_element());
    }
}

struct JsDomHtmlInterfaceEntry {
    const char* tag_name;
    const char* constructor_name;
};

static const JsDomHtmlInterfaceEntry s_dom_html_interfaces[] = {
    {"a", "HTMLAnchorElement"},
    {"area", "HTMLAreaElement"},
    {"audio", "HTMLAudioElement"},
    {"base", "HTMLBaseElement"},
    {"body", "HTMLBodyElement"},
    {"button", "HTMLButtonElement"},
    {"canvas", "HTMLCanvasElement"},
    {"datalist", "HTMLDataListElement"},
    // native details behavior also needs its WebIDL identity for page guards.
    {"details", "HTMLDetailsElement"},
    {"dialog", "HTMLDialogElement"},
    {"embed", "HTMLEmbedElement"},
    {"form", "HTMLFormElement"},
    {"frame", "HTMLFrameElement"},
    {"iframe", "HTMLIFrameElement"},
    {"img", "HTMLImageElement"},
    {"input", "HTMLInputElement"},
    {"label", "HTMLLabelElement"},
    {"link", "HTMLLinkElement"},
    {"meter", "HTMLMeterElement"},
    {"object", "HTMLObjectElement"},
    {"option", "HTMLOptionElement"},
    {"output", "HTMLOutputElement"},
    {"picture", "HTMLPictureElement"},
    {"progress", "HTMLProgressElement"},
    {"select", "HTMLSelectElement"},
    {"selectedcontent", "HTMLSelectedContentElement"},
    {"script", "HTMLScriptElement"},
    {"slot", "HTMLSlotElement"},
    {"source", "HTMLSourceElement"},
    {"style", "HTMLStyleElement"},
    {"template", "HTMLTemplateElement"},
    {"textarea", "HTMLTextAreaElement"},
    {"track", "HTMLTrackElement"},
    {"video", "HTMLVideoElement"},
};

extern "C" int dom_html_interface_count(void) {
    return (int)(sizeof(s_dom_html_interfaces) / sizeof(s_dom_html_interfaces[0]));
}

extern "C" const char* dom_html_interface_ctor_name(int index) {
    if (index < 0 || index >= dom_html_interface_count()) return nullptr;
    return s_dom_html_interfaces[index].constructor_name;
}

extern "C" const char* dom_html_interface_name(void* element) {
    DomElement* elem = (DomElement*)element;
    if (!elem || !elem->tag_name() || elem->tag_name()[0] == '#') return nullptr;
    int count = (int)(sizeof(s_dom_html_interfaces) /
        sizeof(s_dom_html_interfaces[0]));
    for (int i = 0; i < count; i++) {
        if (str_icmp_cstr(elem->tag_name(), s_dom_html_interfaces[i].tag_name) == 0) {
            return s_dom_html_interfaces[i].constructor_name;
        }
    }
    return nullptr;
}

extern "C" const char* dom_element_lookup_namespace_uri(void* element, const char* prefix) {
    return dom_element_lookup_namespace_uri((DomElement*)element, prefix);
}

extern "C" const char* dom_element_attribute_ns(void* element, const char* namespace_uri, const char* local_name) {
    return dom_element_attribute_value_ns((DomElement*)element, namespace_uri, local_name);
}

extern "C" const char* dom_element_namespace_uri(void* element) {
    return dom_element_namespace_uri((DomElement*)element);
}

extern "C" bool dom_element_is_svg(void* element) {
    return dom_element_is_svg((DomElement*)element);
}

static void dom_document_configuration_changed(DomDocument* doc) {
    // document configuration changes selector matches without changing an observable DOM attribute.
    if (doc->root) dom_mutation_notify(DOM_JS_MUTATION_UNKNOWN, doc->root);
    else { doc->advance_mutation_epoch(); doc->style_content_epoch++; }
    if (doc->state) dom_engine_document_request_repaint(doc);
}

extern "C" void dom_css_document_language_changed(void* document) {
    DomDocument* doc = (DomDocument*)document;
    if (doc) dom_document_configuration_changed(doc);
}

extern "C" bool dom_document_set_preferred_languages(void* document, const char* languages) {
    DomDocument* doc = (DomDocument*)document; if (!doc) return false;
    char* replacement = languages ? mem_strdup(languages, MEM_CAT_LAYOUT) : dom_platform_preferred_languages();
    if (!replacement) return false;
    const char* previous = dom_document_preferred_languages(doc);
    if (strcmp(previous, replacement) == 0) { mem_free(replacement); return true; }
    mem_free(doc->services.preferred_languages); doc->services.preferred_languages = replacement;
    // preference changes invalidate the same paint/resource generations as authored SVG mutations.
    dom_document_configuration_changed(doc);
    return true;
}

static const char* dom_svg_interface_name(DomElement* elem) {
    if (!dom_element_is_svg(elem)) return nullptr;
    if (str_icmp_cstr(elem->local_name(), "svg") == 0) return "SVGSVGElement";
    if (str_icmp_cstr(elem->local_name(), "path") == 0) return "SVGPathElement";
    if (str_icmp_cstr(elem->local_name(), "text") == 0 ||
        str_icmp_cstr(elem->local_name(), "tspan") == 0) return "SVGTextContentElement";
    if (str_icmp_cstr(elem->local_name(), "g") == 0 ||
        str_icmp_cstr(elem->local_name(), "rect") == 0 ||
        str_icmp_cstr(elem->local_name(), "circle") == 0 ||
        str_icmp_cstr(elem->local_name(), "ellipse") == 0 ||
        str_icmp_cstr(elem->local_name(), "line") == 0 ||
        str_icmp_cstr(elem->local_name(), "polyline") == 0 ||
        str_icmp_cstr(elem->local_name(), "polygon") == 0 ||
        str_icmp_cstr(elem->local_name(), "image") == 0) {
        return "SVGGraphicsElement";
    }
    return "SVGElement";
}

extern "C" Item dom_get_prototype_value(Item obj) {
    DomNode* node = (DomNode*)dom_unwrap_element(obj);
    const char* ctor_name = "Node";
    if (node && node->is_text()) ctor_name = "Text";
    if (node && node->as_attribute()) ctor_name = "Attr";
    if (node && node->is_comment()) {
        // doctypes share native comment storage but expose their own IDL
        // interface; physical storage does not determine branding (D3.4.7).
        ctor_name = node->node_type == DOM_NODE_DOCTYPE ? "DocumentType" : "Comment";
    }
    if (node && node->is_element()) {
        DomElement* elem = node->as_element();
        if (elem && elem->tag_name() && strcmp(elem->tag_name(), "#document-fragment") == 0) {
            ctor_name = elem->shadow_host_element() ? "ShadowRoot" : "DocumentFragment";
        } else {
            // HTML DOM wrappers need HTMLElement as their immediate prototype so
            // browser-library instanceof checks walk HTMLElement -> Element -> Node.
            const char* svg_interface = dom_svg_interface_name(elem);
            const char* html_interface = svg_interface ? nullptr : dom_html_interface_name(elem);
            ctor_name = svg_interface ? svg_interface : (html_interface ? html_interface :
                ((elem && elem->tag_name() && elem->tag_name()[0] != '#')
                    ? "HTMLElement" : "Element"));
        }
    }
    // HTMLElement construction installs the custom prototype on the wrapper.
    // A registry definition alone does not upgrade inert template children.
    // A realm that publishes Element but not HTMLElement still has to answer
    // for HTML elements, so the miss falls back one interface up.
    Item proto = dom_realm_constructor_prototype(ctor_name);
    if (proto.item == ItemNull.item && strcmp(ctor_name, "HTMLElement") == 0) {
        proto = dom_realm_constructor_prototype("Element");
    }
    return proto;
}

extern "C" Item radiant_dom_wrap_node(void* dom_elem);

// Jube POC: keep existing JS callers stable while wrapper identity moves
// behind the radiant module boundary.
JS_FORWARD_ITEM(dom_wrap_element, (void* dom_elem), radiant_dom_wrap_node, (dom_elem))

extern "C" void* radiant_dom_unwrap_node(Item item);
extern "C" bool radiant_dom_is_node(Item item);

// Jube POC: unwrap/type policy is exposed through the radiant module so DOM
// nodes no longer depend on the retired DOM map wrapper shell.
JS_FORWARD_RETURN(void*, dom_unwrap_element, (Item item), radiant_dom_unwrap_node, (item))

extern "C" bool dom_is_html_canvas_element(Item item) {
    DomNode* node = (DomNode*)dom_unwrap_element(item);
    DomElement* element = node ? node->as_element() : nullptr;
    return element && element->tag() == MARKUP_NAME_CANVAS;
}

extern "C" void* dom_unwrap_element_impl(Item item) {
    TypeId tid = get_type_id(item);
    if (tid == LMD_TYPE_VELMT || tid == LMD_TYPE_VMAP) {
        // Only Radiant-branded virtual containers unwrap as DOM nodes;
        // style/CSSOM VMaps
        // must stop here or Radiant and DOM unwrap helpers recurse forever.
        if (radiant_dom_is_node(item)) return virtual_host_data(item);
        DomDocument* doc = js_document_proxy_doc_from_item(item);
        return doc ? dom_get_or_create_doc_node(doc) : nullptr;
    }
    return nullptr;
}

// Jube POC: use the module-owned type test so later native wrappers do not
// need every caller to know the concrete carrier representation.
JS_FORWARD_RETURN(bool, dom_is_node, (Item item), radiant_dom_is_node, (item))

typedef enum DomCollectionVArrayKind {
    DOM_VARRAY_CHILD_NODES,
    DOM_VARRAY_ELEMENT_CHILDREN,
    DOM_VARRAY_DOCUMENT_FORMS,
    DOM_VARRAY_DOCUMENT_LINKS,
    DOM_VARRAY_FORM_ELEMENTS,
    DOM_VARRAY_LOOKUP_TAG,
    DOM_VARRAY_LOOKUP_CLASS,
    DOM_VARRAY_LOOKUP_NAME,
    DOM_VARRAY_SELECT_OPTIONS,
    DOM_VARRAY_SELECT_SELECTED_OPTIONS,
    DOM_VARRAY_DIRECT_TAG,
    DOM_VARRAY_TABLE_ROWS,
    DOM_VARRAY_TABLE_ROW_CELLS,
    DOM_VARRAY_ATTRIBUTES,
    DOM_VARRAY_CLASS_LIST,
    DOM_VARRAY_REL_LIST,
    DOM_VARRAY_DATALIST_OPTIONS,
    DOM_VARRAY_CONTROL_LABELS,
    DOM_VARRAY_PART_LIST,
} DomCollectionVArrayKind;

typedef struct DomCollectionVArray {
    Item owner;
    Item query;
    DomCollectionVArrayKind kind;
    bool include_root;
} DomCollectionVArray;

static DomElement* dom_collection_varray_owner(void* data) {
    DomCollectionVArray* collection = (DomCollectionVArray*)data;
    if (!collection) return nullptr;
    DomNode* node = (DomNode*)dom_unwrap_element(collection->owner);
    return node && node->is_element() ? node->as_element() : nullptr;
}

static const char* dom_token_list_attribute_name(const DomCollectionVArray* collection) {
    if (!collection) return nullptr;
    if (collection->kind == DOM_VARRAY_CLASS_LIST) return "class";
    if (collection->kind == DOM_VARRAY_REL_LIST) return "rel";
    if (collection->kind == DOM_VARRAY_PART_LIST) return "part";
    return nullptr;
}

static bool dom_token_list_is_ascii_whitespace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

static StrView dom_token_list_next(StrView& remaining) {
    if (!remaining.length) return {};
    const char* end = remaining.str + remaining.length;
    const char* start = remaining.str;
    while (start < end && dom_token_list_is_ascii_whitespace(*start)) start++;
    const char* next = start;
    while (next < end && !dom_token_list_is_ascii_whitespace(*next)) next++;
    remaining = {next, (size_t)(end - next)};
    return {start, (size_t)(next - start)};
}

static StrView dom_token_list_value(const DomCollectionVArray* collection) {
    DomElement* owner = collection ? dom_collection_varray_owner((void*)collection) : nullptr;
    const char* name = dom_token_list_attribute_name(collection);
    StrView value = {};
    if (owner && name) value.str = dom_element_attribute_value_ns(owner, "", name, &value.length);
    return value;
}

static bool dom_token_list_token_at(const DomCollectionVArray* collection,
                                    int64_t target, const char** token_start,
                                    size_t* token_len) {
    if (target < 0 || !token_start || !token_len) return false;
    StrView value = dom_token_list_value(collection);
    for (StrView token = dom_token_list_next(value); token.length; token = dom_token_list_next(value)) {
        if (target-- != 0) continue;
        *token_start = token.str;
        *token_len = token.length;
        return true;
    }
    return false;
}

static int64_t dom_token_list_count(StrView value) {
    int64_t count = 0;
    while (dom_token_list_next(value).length) count++;
    return count;
}

static bool dom_collection_element_has_name(DomElement* elem, const char* name) {
    const char* id = elem->get_attribute("id");
    const char* attr_name = elem->get_attribute("name");
    return (id && strcmp(id, name) == 0) ||
        (attr_name && strcmp(attr_name, name) == 0);
}

static bool dom_collection_varray_matches(DomElement* elem,
                                           DomCollectionVArray* collection) {
    if (!elem || !collection) return false;
    const char* query = is_text_type_id(get_type_id(collection->query))
        ? collection->query.get_chars() : "";
    switch (collection->kind) {
    case DOM_VARRAY_DATALIST_OPTIONS:
        return dom_element_is_html_tag(elem, MARKUP_NAME_OPTION);
    case DOM_VARRAY_DOCUMENT_FORMS:
        return elem->tag_name() && str_icmp_cstr(elem->tag_name(), "form") == 0;
    case DOM_VARRAY_DOCUMENT_LINKS:
        // HTMLDocument.links contains only hyperlink-bearing a and area elements.
        return elem->has_attribute("href") &&
            (_is_tag(elem, "a") || _is_tag(elem, "area"));
    case DOM_VARRAY_FORM_ELEMENTS:
        return _is_listed_form_control(elem) &&
            (!query[0] || dom_collection_element_has_name(elem, query));
    case DOM_VARRAY_LOOKUP_TAG:
        return elem->tag_name() && query &&
            ((query[0] == '*' && query[1] == '\0') ||
             str_icmp_cstr(elem->tag_name(), query) == 0);
    case DOM_VARRAY_LOOKUP_CLASS:
        for (int index = 0; query && index < elem->class_count(); index++) {
            if (elem->class_names()[index] &&
                    strcmp(elem->class_names()[index], query) == 0) return true;
        }
        return false;
    case DOM_VARRAY_LOOKUP_NAME: {
        const char* name = elem->get_attribute("name");
        return name && query && strcmp(name, query) == 0;
    }
    case DOM_VARRAY_DIRECT_TAG:
        return elem->tag_name() && query &&
            str_icmp_cstr(elem->tag_name(), query) == 0;
    default:
        return false;
    }
}

static DomElement* dom_collection_varray_find_rec(DomNode* node,
        DomCollectionVArray* collection, int64_t target, int64_t* seen) {
    while (node) {
        if (node->is_element()) {
            DomElement* elem = node->as_element();
            if (dom_collection_varray_matches(elem, collection)) {
                if (*seen == target) return elem;
                (*seen)++;
            }
            DomElement* found = dom_collection_varray_find_rec(
                dom_first_script_visible_child(elem), collection, target, seen);
            if (found) return found;
        }
        // layout pseudo nodes have no script identity or lifecycle wrapper pin.
        node = dom_next_script_visible_sibling(node);
    }
    return nullptr;
}

static DomElement* dom_find_select_option(DomElement* select, bool selected_only,
                                          int64_t target, int64_t* seen) {
    for (DomElement* option = dom_select_next_option(select, nullptr); option;
         option = dom_select_next_option(select, option)) {
        if (selected_only && !_get_selectedness(option)) continue;
        if (*seen == target) return option;
        (*seen)++;
    }
    return nullptr;
}

static const char* dom_collection_attribute_name_at(DomElement* owner,
                                                     int64_t target) {
    if (!owner || target < 0) return nullptr;
    int attr_count = 0;
    int64_t seen = 0;
    const char** attr_names = owner->attribute_names(&attr_count);
    for (int index = 0; attr_names && index < attr_count; index++) {
        const char* name = attr_names[index];
        if (!name || dom_is_internal_attr(name)) continue;
        if (seen++ == target) return name;
    }
    return nullptr;
}

static int64_t dom_collection_attribute_count(DomElement* owner) {
    if (!owner) return 0;
    int attr_count = 0;
    int64_t visible = 0;
    const char** attr_names = owner->attribute_names(&attr_count);
    for (int index = 0; attr_names && index < attr_count; index++) {
        if (attr_names[index] && !dom_is_internal_attr(attr_names[index])) visible++;
    }
    return visible;
}

static Item dom_collection_attribute_item(DomElement* owner, const char* name) {
    if (!owner || !name || dom_is_internal_attr(name)) return ItemNull;
    DomAttr* attribute = dom_element_attribute_node(owner, name);
    if (!attribute) return ItemNull;
    attribute->owner_changed = dom_attribute_node_owner_changed;
    return dom_wrap_element(attribute);
}

static Item dom_collection_attribute_item_at(DomElement* owner, int64_t index) {
    if (index < 0) return ItemNull;
    DomAttributeIterator iterator = dom_element_attribute_iterator(owner);
    DomAttributeView attribute;
    int64_t seen = 0;
    while (dom_element_next_attribute(&iterator, &attribute)) {
        if (dom_is_internal_attr(attribute.qualified_name) || seen++ != index) continue;
        DomAttr* node = dom_element_attribute_node_ns(owner, attribute.namespace_uri, attribute.local_name);
        if (!node) return ItemNull;
        node->owner_changed = dom_attribute_node_owner_changed;
        return dom_wrap_element(node);
    }
    return ItemNull;
}

static DomElement* dom_collection_direct_rows_at(DomElement* parent,
        int64_t target, int64_t* seen) {
    if (!parent || !seen) return nullptr;
    for (DomNode* child = dom_first_script_visible_child(parent); child;
         child = dom_next_script_visible_sibling(child)) {
        if (!child->is_element() || !_is_tag(child->as_element(), "tr")) continue;
        if (*seen == target) return child->as_element();
        (*seen)++;
    }
    return nullptr;
}

static DomElement* dom_collection_table_rows_at(DomElement* table,
        int64_t target, int64_t* seen) {
    if (!table || !seen) return nullptr;
    // HTMLTableElement.rows groups header rows first and footer rows last,
    // independently of where a parser placed those section elements.
    for (int phase = 0; phase < 4; phase++) {
        for (DomNode* child = dom_first_script_visible_child(table); child;
             child = dom_next_script_visible_sibling(child)) {
            if (!child->is_element()) continue;
            DomElement* section = child->as_element();
            bool direct_row = phase == 1 && _is_tag(section, "tr");
            bool section_rows = (phase == 0 && _is_tag(section, "thead")) ||
                (phase == 2 && _is_tag(section, "tbody")) ||
                (phase == 3 && _is_tag(section, "tfoot"));
            if (direct_row) {
                if (*seen == target) return section;
                (*seen)++;
            } else if (section_rows) {
                DomElement* found = dom_collection_direct_rows_at(
                    section, target, seen);
                if (found) return found;
            }
        }
    }
    return nullptr;
}

static DomNode* dom_collection_varray_walk(void* data, int64_t target,
                                           int64_t* out_count) {
    DomCollectionVArray* collection = (DomCollectionVArray*)data;
    DomElement* owner = dom_collection_varray_owner(data);
    if (!collection || !owner) return nullptr;
    int64_t seen = 0;
    if (collection->kind == DOM_VARRAY_CHILD_NODES ||
            collection->kind == DOM_VARRAY_ELEMENT_CHILDREN ||
            collection->kind == DOM_VARRAY_DIRECT_TAG ||
            collection->kind == DOM_VARRAY_TABLE_ROW_CELLS) {
        for (DomNode* child = dom_first_script_visible_child(owner); child;
             child = dom_next_script_visible_sibling(child)) {
            if (collection->kind != DOM_VARRAY_CHILD_NODES &&
                    !child->is_element()) continue;
            if (collection->kind == DOM_VARRAY_DIRECT_TAG &&
                    !dom_collection_varray_matches(child->as_element(), collection)) continue;
            if (collection->kind == DOM_VARRAY_TABLE_ROW_CELLS &&
                    !_is_tag(child->as_element(), "td") &&
                    !_is_tag(child->as_element(), "th")) continue;
            if (seen == target) return child;
            seen++;
        }
        if (out_count) *out_count = seen;
        return nullptr;
    }
    if (collection->kind == DOM_VARRAY_TABLE_ROWS) {
        DomElement* found = dom_collection_table_rows_at(owner, target, &seen);
        if (out_count) *out_count = seen;
        return found;
    }
    if (collection->kind == DOM_VARRAY_SELECT_OPTIONS ||
            collection->kind == DOM_VARRAY_SELECT_SELECTED_OPTIONS) {
        if (collection->kind == DOM_VARRAY_SELECT_SELECTED_OPTIONS) {
            _select_normalize_native(owner);
        }
        DomNode* found = dom_find_select_option(owner,
            collection->kind == DOM_VARRAY_SELECT_SELECTED_OPTIONS,
            target, &seen);
        if (out_count) *out_count = seen;
        return found;
    }
    if (collection->kind == DOM_VARRAY_CONTROL_LABELS) {
        // The same object observes the control's current tree, including moves and hiding.
        if (radiant_is_labelable(owner)) {
            DomNode* root = dom_source_tree_root(owner);
            for (DomNode* node = root; node; node = dom_source_next_in_tree(root, node)) {
                if (radiant_label_control(node->as_element()) == owner && seen++ == target)
                    return node;
            }
        }
        if (out_count) *out_count = seen;
        return nullptr;
    }
    DomNode* first = collection->include_root
        ? (DomNode*)owner : dom_first_script_visible_child(owner);
    DomNode* found = (DomNode*)dom_collection_varray_find_rec(
        first, collection, target, &seen);
    if (out_count) *out_count = seen;
    return found;
}

static int64_t dom_collection_varray_count(void* data) {
    DomCollectionVArray* collection = (DomCollectionVArray*)data;
    if (collection && collection->kind == DOM_VARRAY_ATTRIBUTES) {
        return dom_collection_attribute_count(dom_collection_varray_owner(data));
    }
    if (dom_token_list_attribute_name(collection)) {
        return dom_token_list_count(dom_token_list_value(collection));
    }
    int64_t count = 0;
    (void)dom_collection_varray_walk(data, -1, &count);
    return count;
}

static VirtualOpStatus dom_collection_varray_get(void* data, int64_t index,
                                                  Item* out) {
    if (!out) return VIRTUAL_OP_ERROR;
    DomCollectionVArray* collection = (DomCollectionVArray*)data;
    if (collection && collection->kind == DOM_VARRAY_ATTRIBUTES) {
        DomElement* owner = dom_collection_varray_owner(data);
        const char* name = dom_collection_attribute_name_at(owner, index);
        if (!name) return VIRTUAL_OP_MISSING;
        *out = dom_collection_attribute_item_at(owner, index);
        // attribute entries now carry native Attr identity, including indexed reads.
        return get_type_id(*out) == LMD_TYPE_VELMT
            ? VIRTUAL_OP_OK : VIRTUAL_OP_ERROR;
    }
    if (dom_token_list_attribute_name(collection)) {
        const char* token_start = nullptr;
        size_t token_len = 0;
        if (!dom_token_list_token_at(collection, index, &token_start, &token_len)) {
            return VIRTUAL_OP_MISSING;
        }
        *out = js_name_item(token_start, (int)token_len);
        return VIRTUAL_OP_OK;
    }
    DomNode* node = index < 0 ? nullptr
        : dom_collection_varray_walk(data, index, nullptr);
    if (!node) return VIRTUAL_OP_MISSING;
    *out = dom_wrap_element((void*)node);
    return get_type_id(*out) == LMD_TYPE_VELMT
        ? VIRTUAL_OP_OK : VIRTUAL_OP_ERROR;
}

static VirtualOpStatus dom_collection_varray_readonly_set(
        void* data, int64_t index, Item value, Item* out) {
    (void)data; (void)index; (void)value; (void)out;
    return VIRTUAL_OP_READONLY;
}

static VirtualOpStatus dom_collection_varray_readonly_splice(
        void* data, int64_t start, int64_t remove_count,
        const Item* values, int64_t value_count, Item* out) {
    (void)data; (void)start; (void)remove_count;
    (void)values; (void)value_count; (void)out;
    return VIRTUAL_OP_READONLY;
}

static void dom_collection_varray_destroy(void* data) {
    mem_free(data);
}

static void dom_collection_varray_trace(void* data, gc_heap* gc) {
    DomCollectionVArray* collection = (DomCollectionVArray*)data;
    if (!collection || !gc) return;
    gc_mark_item(gc, collection->owner.item);
    gc_mark_item(gc, collection->query.item);
}

extern "C" const VArrayVtable dom_child_collection_varray_vtable = {
    {LAMBDA_VIRTUAL_ABI_VERSION, LMD_TYPE_VARRAY, {0, 0, 0},
     dom_collection_varray_destroy, dom_collection_varray_trace, nullptr},
    {dom_collection_varray_count,
     dom_collection_varray_get,
     dom_collection_varray_readonly_set,
     dom_collection_varray_readonly_splice}
};

typedef struct DomStaticVArray {
    Item items;
} DomStaticVArray;

static int64_t dom_static_items_count(Item items) {
    TypeId type = get_type_id(items);
    if (type == LMD_TYPE_ARRAY) return items.array ? items.array->length : 0;
    if (type == LMD_TYPE_ARRAY_NUM) {
        return items.array_num ? items.array_num->length : 0;
    }
    return 0;
}

static int64_t dom_static_varray_count(void* data) {
    DomStaticVArray* collection = (DomStaticVArray*)data;
    return collection ? dom_static_items_count(collection->items) : 0;
}

static VirtualOpStatus dom_static_varray_get(
        void* data, int64_t index, Item* out) {
    DomStaticVArray* collection = (DomStaticVArray*)data;
    if (!collection || !out || index < 0 ||
            index >= dom_static_items_count(collection->items)) {
        return VIRTUAL_OP_MISSING;
    }
    *out = item_at(collection->items, index);
    return VIRTUAL_OP_OK;
}

static void dom_static_varray_trace(void* data, gc_heap* gc) {
    DomStaticVArray* collection = (DomStaticVArray*)data;
    if (collection && gc) gc_mark_item(gc, collection->items.item);
}

extern "C" const VArrayVtable dom_static_varray_vtable = {
    {LAMBDA_VIRTUAL_ABI_VERSION, LMD_TYPE_VARRAY, {0, 0, 0},
     dom_collection_varray_destroy, dom_static_varray_trace, nullptr},
    {dom_static_varray_count,
     dom_static_varray_get,
     dom_collection_varray_readonly_set,
     dom_collection_varray_readonly_splice}
};

extern "C" Item dom_static_collection_from_array(
        Item items, const void* host_type) {
    if (!is_materialized_array_type_id(get_type_id(items))) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> items_root(roots, items);
    DomStaticVArray* collection = (DomStaticVArray*)mem_calloc(
        1, sizeof(DomStaticVArray), MEM_CAT_JS_RUNTIME);
    if (!collection) return ItemNull;
    collection->items = items_root.get();
    Item result = varray_new(&dom_static_varray_vtable, collection,
        host_type, collection);
    if (get_type_id(result) != LMD_TYPE_VARRAY) {
        dom_collection_varray_destroy(collection);
        return ItemNull;
    }
    return result;
}

extern "C" Item dom_static_node_list_from_array(Item items) {
    return dom_static_collection_from_array(
        items, dom_node_list_host_type());
}

extern "C" Item dom_static_radio_node_list_from_array(Item items) {
    return dom_static_collection_from_array(
        items, dom_radio_node_list_host_type());
}

extern "C" Item dom_static_rect_list_from_array(Item items) {
    return dom_static_collection_from_array(
        items, dom_rect_list_host_type());
}

static Item dom_collection_varray_new(Item owner,
    DomCollectionVArrayKind kind, Item query, bool include_root,
    const void* host_type);

extern "C" int dom_child_collection_named_get(Item receiver, Item key, Item* out) {
    if (!out || get_type_id(receiver) != LMD_TYPE_VARRAY) return 0;
    RootFrame roots(4);
    Rooted<Item> receiver_root(roots, receiver);
    Rooted<Item> key_root(roots, key);
    Rooted<Item> candidate_root(roots, ItemNull);
    Rooted<Item> first_root(roots, ItemNull);
    const char* name = fn_to_cstr(key_root.get());
    if (!name || !name[0]) return 0;
    DomCollectionVArray* collection = receiver.varray->vtable == &dom_child_collection_varray_vtable
        ? (DomCollectionVArray*)receiver.varray->data : nullptr;
    if (collection && collection->kind == DOM_VARRAY_ATTRIBUTES) {
        DomElement* owner = dom_collection_varray_owner(collection);
        int64_t count = dom_collection_attribute_count(owner);
        for (int64_t index = 0; index < count; index++) {
            const char* candidate = dom_collection_attribute_name_at(owner, index);
            if (candidate && strcmp(candidate, name) == 0) {
                *out = dom_collection_attribute_item(owner, candidate);
                return 1;
            }
        }
        return 0;
    }
    bool form_controls = collection && collection->kind == DOM_VARRAY_FORM_ELEMENTS;
    int64_t count = varray_count(receiver_root.get().varray);
    for (int64_t index = 0; index < count; index++) {
        candidate_root.set(varray_get(receiver_root.get().varray, index));
        DomNode* node = (DomNode*)dom_unwrap_element(candidate_root.get());
        if (!node || !node->is_element()) continue;
        DomElement* elem = node->as_element();
        if (!dom_collection_element_has_name(elem, name)) continue;
        if (!form_controls) { *out = candidate_root.get(); return 1; }
        if (first_root.get().item == ITEM_NULL) { first_root.set(candidate_root.get()); continue; }
        // multiple named controls require a live NodeList, not the first match.
        key_root.set(js_name_item(name));
        *out = dom_collection_varray_new(collection->owner,
            DOM_VARRAY_FORM_ELEMENTS, key_root.get(), false,
            dom_radio_node_list_host_type());
        return 1;
    }
    if (first_root.get().item == ITEM_NULL) return 0;
    *out = first_root.get();
    return 1;
}

extern "C" int dom_child_collection_named_has(Item receiver, Item key, Item* out) {
    if (!out) return 0;
    Item ignored = ItemNull;
    *out = (Item){.item = b2it(
        dom_child_collection_named_get(receiver, key, &ignored) ? 1 : 0)};
    return 1;
}

static Item dom_collection_varray_new(Item owner,
        DomCollectionVArrayKind kind, Item query, bool include_root,
        const void* host_type) {
    RootFrame roots(2);
    Rooted<Item> owner_root(roots, owner);
    Rooted<Item> query_root(roots, query);
    DomCollectionVArray* collection = (DomCollectionVArray*)mem_calloc(
        1, sizeof(DomCollectionVArray), MEM_CAT_JS_RUNTIME);
    if (!collection) return ItemNull;
    collection->owner = owner_root.get();
    collection->query = query_root.get();
    collection->kind = kind;
    collection->include_root = include_root;
    Item result = varray_new(&dom_child_collection_varray_vtable, collection,
                             host_type, collection);
    if (get_type_id(result) != LMD_TYPE_VARRAY) {
        dom_collection_varray_destroy(collection);
        return ItemNull;
    }
    return result;
}

static Item dom_live_table_collection(DomElement* elem,
        DomCollectionVArrayKind kind) {
    if (!elem) return ItemNull;
    Item owner = dom_wrap_element((void*)elem);
    return dom_collection_varray_new(owner, kind, ItemNull, false,
        dom_html_collection_host_type());
}

static Item dom_live_direct_tag_collection(DomElement* elem, const char* tag) {
    if (!elem || !tag) return ItemNull;
    RootFrame roots(2);
    Rooted<Item> owner(roots, dom_wrap_element((void*)elem));
    Rooted<Item> query(roots, js_name_item(tag));
    return dom_collection_varray_new(owner.get(), DOM_VARRAY_DIRECT_TAG,
        query.get(), false, dom_html_collection_host_type());
}

static Item dom_table_first_section(DomElement* table, const char* tag) {
    if (!table || !tag) return ItemNull;
    for (DomNode* child = dom_first_script_visible_child(table); child;
         child = dom_next_script_visible_sibling(child)) {
        if (child->is_element() && _is_tag(child->as_element(), tag)) {
            return dom_wrap_element(child->as_element());
        }
    }
    return ItemNull;
}

static Item dom_table_row_insert_cell(Item index_arg);

static Item dom_text_replace_data_method(DomText* text_node, Item offset_arg,
                                            Item count_arg, Item data_arg);
static Item dom_text_insert_data_method(DomText* text_node, Item offset_arg,
                                           Item data_arg);
static Item dom_text_append_data_method(DomText* text_node, Item data_arg);
static Item dom_text_delete_data_method(DomText* text_node, Item offset_arg,
                                           Item count_arg);
static Item dom_text_substring_data_method(DomText* text_node, Item offset_arg,
                                              Item count_arg);
static Item dom_text_split_method(DomText* text_node, Item offset_arg);
static Item js_text_data_body(Item callee, Item this_value, Item* args,
                              int argc, uint64_t* result_home);
static void dom_expando_flag_set(DomElement* elem, const char* name, Item value);
extern "C" Item dom_live_child_collection_bridge(void* elem_ptr, bool elements_only) {
    DomElement* elem = (DomElement*)elem_ptr;
    if (!elem) return ItemNull;
    Item owner = dom_wrap_element((void*)elem);
    if (get_type_id(owner) != LMD_TYPE_VELMT) return ItemNull;
    const void* host_type = elements_only
        ? dom_html_collection_host_type()
        : dom_node_list_host_type();
    return dom_collection_varray_new(owner,
        elements_only ? DOM_VARRAY_ELEMENT_CHILDREN : DOM_VARRAY_CHILD_NODES,
        ItemNull, false, host_type);
}

extern "C" Item dom_attribute_collection_bridge(void* elem_ptr) {
    DomElement* elem = (DomElement*)elem_ptr;
    if (!elem) return ItemNull;
    Item owner = dom_wrap_element(elem);
    return dom_collection_varray_new(owner, DOM_VARRAY_ATTRIBUTES,
        ItemNull, false, dom_named_node_map_host_type());
}

static Item dom_token_list_collection_bridge(DomElement* elem,
                                             DomCollectionVArrayKind kind) {
    if (!elem) return ItemNull;
    Item owner = dom_wrap_element(elem);
    return dom_collection_varray_new(owner, kind,
        ItemNull, false, dom_token_list_host_type());
}

extern "C" Item dom_live_document_forms_bridge(void* doc_ptr) {
    DomDocument* doc = (DomDocument*)doc_ptr;
    Item owner = doc && doc->root ? dom_wrap_element(doc->root) : ItemNull;
    return dom_collection_varray_new(owner, DOM_VARRAY_DOCUMENT_FORMS,
        ItemNull, true, dom_html_collection_host_type());
}

static Item dom_live_document_links_bridge(DomDocument* doc) {
    Item owner = doc && doc->root ? dom_wrap_element(doc->root) : ItemNull;
    return dom_collection_varray_new(owner, DOM_VARRAY_DOCUMENT_LINKS,
        ItemNull, true, dom_html_collection_host_type());
}

extern "C" Item dom_live_form_elements_bridge(void* elem_ptr) {
    DomElement* form = (DomElement*)elem_ptr;
    Item owner = form ? dom_wrap_element(form) : ItemNull;
    return dom_collection_varray_new(owner, DOM_VARRAY_FORM_ELEMENTS,
        ItemNull, false, dom_html_form_controls_collection_host_type());
}

static Item dom_cached_live_collection(DomElement* element, const char* cache_name,
                                       DomCollectionVArrayKind kind, const void* host_type) {
    RootFrame roots(4);
    Rooted<Item> owner(roots, dom_wrap_element(element));
    Rooted<Item> cache(roots, expando_get_or_create_map(element));
    Rooted<Item> key(roots, js_name_item(cache_name));
    Rooted<Item> result(roots, cache.get().item != ITEM_NULL ? dom_realm_get(cache.get(), key.get()) : ItemNull);
    if (get_type_id(result.get()) != LMD_TYPE_VARRAY) {
        result.set(dom_collection_varray_new(owner.get(), kind, ItemNull, false, host_type));
        if (cache.get().item != ITEM_NULL) dom_realm_set(cache.get(), key.get(), result.get());
    }
    return result.get();
}

static Item dom_label_property(DomElement* element, DomLabelProperty property) {
    if (property == DomLabelProperty::labels) {
        return radiant_is_labelable(element)
            ? dom_cached_live_collection(element, "__labels", DOM_VARRAY_CONTROL_LABELS, dom_node_list_host_type())
            : ItemNull;
    }
    DomElement* related = property == DomLabelProperty::control
        ? radiant_label_control(element) : radiant_label_form(element);
    return related ? dom_wrap_element(related) : ItemNull;
}

extern "C" Item dom_core_label_control(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    return dom_label_property(node ? node->as_element() : nullptr, DomLabelProperty::control);
}

Item dom_read_label_property(Item receiver, const char* interface_name, DomLabelProperty property) {
    DomNode* node = (DomNode*)dom_unwrap_element(receiver);
    DomElement* element = node ? node->as_element() : nullptr;
    const char* actual_interface = dom_element_html_tag(element) ? dom_html_interface_name(element) : nullptr;
    if (!actual_interface || strcmp(actual_interface, interface_name) != 0)
        return dom_raise_type_error("Illegal label property receiver");
    return dom_label_property(element, property);
}

#define JS_DOM_DOCUMENT_LOOKUP_BRIDGE(name, kind, host_type_fn) \
extern "C" Item name(void* doc_ptr, Item query) { \
    DomDocument* doc = (DomDocument*)doc_ptr; \
    RootFrame roots(2); \
    Rooted<Item> owner(roots, doc && doc->root ? dom_wrap_element(doc->root) : ItemNull); \
    Rooted<Item> text(roots, js_to_string(query)); \
    return dom_collection_varray_new(owner.get(), kind, text.get(), true, host_type_fn()); \
}
#define JS_DOM_ELEMENT_LOOKUP_BRIDGE(name, kind) \
extern "C" Item name(void* elem_ptr, Item query) { \
    DomElement* elem = (DomElement*)elem_ptr; \
    RootFrame roots(2); \
    Rooted<Item> owner(roots, elem ? dom_wrap_element(elem) : ItemNull); \
    Rooted<Item> text(roots, js_to_string(query)); \
    return dom_collection_varray_new(owner.get(), kind, text.get(), false, \
        dom_html_collection_host_type()); \
}
JS_DOM_DOCUMENT_LOOKUP_BRIDGE(dom_live_document_get_elements_by_tag_name_bridge,
    DOM_VARRAY_LOOKUP_TAG, dom_html_collection_host_type)
JS_DOM_DOCUMENT_LOOKUP_BRIDGE(dom_live_document_get_elements_by_class_name_bridge,
    DOM_VARRAY_LOOKUP_CLASS, dom_html_collection_host_type)
JS_DOM_DOCUMENT_LOOKUP_BRIDGE(dom_live_document_get_elements_by_name_bridge,
    DOM_VARRAY_LOOKUP_NAME, dom_node_list_host_type)
JS_DOM_ELEMENT_LOOKUP_BRIDGE(dom_live_element_get_elements_by_tag_name_bridge,
    DOM_VARRAY_LOOKUP_TAG)
JS_DOM_ELEMENT_LOOKUP_BRIDGE(dom_live_element_get_elements_by_class_name_bridge,
    DOM_VARRAY_LOOKUP_CLASS)
#undef JS_DOM_ELEMENT_LOOKUP_BRIDGE
#undef JS_DOM_DOCUMENT_LOOKUP_BRIDGE

// ============================================================================
// Document Proxy Object
// ============================================================================

static DomDocument* js_document_proxy_doc_from_item(Item item) {
    TypeId tid = get_type_id(item);
    if (is_virtual_container_type_id(tid)) {
        const void* host_type = virtual_host_type(item);
        void* host_data = virtual_host_data(item);
        // ESO102: a Document-typed wrapper carries the #document *node* now.
        // The old proxy carried the document itself, and reading the new
        // host_data through that cast is what crashed -- the JIT recovered from
        // it, so it surfaced as "JS execution failed" with no exception.
        if (host_type == radiant_dom_document_host_type() ||
                host_type == radiant_dom_foreign_document_host_type()) {
            DomNode* n = (DomNode*)host_data;
            DomElement* e = (n && n->is_element()) ? n->as_element() : nullptr;
            DomDocument* doc = e ? e->doc : nullptr;
            return doc ? doc : (_js_main_document ? _js_main_document : _js_current_document);
        }
        if (host_type == (const void*)&js_foreign_doc_vmap_marker) {
            return (DomDocument*)host_data;
        }
        // non-document virtual projections must not re-enter dom_unwrap_element:
        // it delegates here after rejecting their host type (D9.5.5).
        return nullptr;
    }
    return nullptr;
}

// Returns the DomDocument* if `item` is a foreign-doc wrapper, else null.
extern "C" void* dom_get_foreign_doc(Item item) {
    TypeId tid = get_type_id(item);
    if (is_virtual_container_type_id(tid)) {
        const void* host_type = virtual_host_type(item);
        void* native = virtual_host_data(item);
        if (host_type == (const void*)&js_foreign_doc_vmap_marker) return native;
        if (host_type == radiant_dom_foreign_document_host_type()) {
            DomNode* node = (DomNode*)native;
            DomElement* elem = node && node->is_element() ? node->as_element() : nullptr;
            return elem ? (void*)elem->doc : nullptr;
        }
        return nullptr;
    }
    return nullptr;
}

// Returns true if `item` is the document.implementation singleton.
extern "C" bool dom_is_implementation(Item item) {
    TypeId tid = get_type_id(item);
    if (tid != LMD_TYPE_MAP) return false;
    return dom_implementation_item.item != 0 &&
        item.item == dom_implementation_item.item;
}

extern "C" Item js_get_document_object_value() {
    if (!dom_ensure_roots()) return ItemNull;
    // ESO102: `document` IS the document node's wrapper. The proxy was a second
    // VMap carrying a DomDocument*, so identity depended on which door you came
    // through -- documentElement.parentNode gave one and `document` the other.
    return doc_to_proxy_item(_js_main_document);
}

// Dispatch property access on the document proxy object.
JS_FORWARD_ITEM(dom_document_proxy_get_property, (Item prop_name),
    dom_document_get_property, (prop_name))

static Item dom_document_set_domain(DomDocument* document, Item value) {
    Item domain_value = js_to_string(value);
    if (item_is_error(domain_value)) return domain_value;
    const char* requested = fn_to_cstr(domain_value);
    const char* host = document && document->url
        ? url_get_hostname(document->url) : nullptr;
    if (!document || !document->document_pool || !requested ||
            !cookie_domain_matches(host, requested) ||
            is_public_suffix(requested[0] == '.' ? requested + 1 : requested)) {
        return js_throw_named_error_text("SecurityError",
            "document.domain must be a registrable suffix of the current host");
    }

    const char* normalized = requested[0] == '.' ? requested + 1 : requested;
    document->document_domain = lam::own(pool_strdup(document->document_pool, normalized));
    if (!document->document_domain) {
        return js_throw_named_error_text("InvalidStateError",
            "document.domain allocation failed");
    }
    return value;
}

static CookieJar* dom_document_cookie_jar(DomDocument* document) {
    if (_js_current_ui_context && _js_current_ui_context->browsing_session) {
        CookieJar* jar = session_cookie_jar(_js_current_ui_context->browsing_session);
        if (jar) return jar;
    }
    return document && document->resource_manager
        ? document->resource_manager->cookie_jar : nullptr;
}

extern "C" bool dom_cookies_enabled(void) {
    return dom_document_cookie_jar((DomDocument*)dom_get_document()) != nullptr;
}

static Item dom_document_cookie_value(DomDocument* document) {
    CookieJar* jar = dom_document_cookie_jar(document);
    const char* href = document && document->url ? url_get_href(document->url) : nullptr;
    if (!jar || !href) return js_name_item("");
    char* value = cookie_jar_build_document_cookie(jar, href);
    if (!value) return js_name_item("");
    Item result = js_name_item(value);
    mem_free(value);
    return result;
}

static DomElement* dom_document_title_element(DomDocument* document, bool create) {
    DomElement* root = document ? document->root.get() : nullptr;
    if (!root) return nullptr;
    bool svg = root->tag() == MARKUP_NAME_SVG &&
        strcmp(dom_element_namespace_uri(root), "http://www.w3.org/2000/svg") == 0;
    DomElement* parent = svg ? root : nullptr;
    for (DomNode* node = root; node; node = dom_source_next_in_tree(root, node)) {
        if (!node->is_element()) continue;
        DomElement* element = node->as_element();
        if (svg) {
            if (node->parent == root && element->tag() == MARKUP_NAME_TITLE &&
                strcmp(dom_element_namespace_uri(element), dom_element_namespace_uri(root)) == 0)
                return element;
        } else {
            if (dom_element_is_html_tag(element, MARKUP_NAME_TITLE)) return element;
            if (!parent && node->parent == root && dom_element_is_html_tag(root, MARKUP_NAME_HTML) &&
                dom_element_is_html_tag(element, MARKUP_NAME_HEAD)) parent = element;
        }
    }
    if (!create || !parent) return nullptr;
    DomElement* title = (DomElement*)dom_create_backed_element_ns_bridge(
        document, "title", dom_element_namespace_uri(parent));
    if (!title) return nullptr;
    RootFrame roots(2);
    Rooted<Item> child(roots, dom_wrap_element(title)),
        reference(roots, svg && parent->first_child
            ? dom_wrap_element(parent->first_child) : ItemNull);
    Item inserted = dom_insert_before_bridge(parent, child.get(), reference.get());
    return item_is_error(inserted) ? nullptr : title;
}

static bool dom_replace_text_content(DomElement* element, Item text);

static Item dom_document_set_title(DomDocument* document, Item value) {
    RootFrame roots(2);
    Rooted<Item> original(roots, value), text(roots, js_to_string(original.get()));
    if (item_is_error(text.get())) return text.get();
    // title is document-owned text, not a realm-wide cached reflection value.
    DomElement* title = dom_document_title_element(document, true);
    if (title && !dom_replace_text_content(title, text.get())) return ItemError;
    return original.get();
}

// Dispatch property set on the document proxy object.
// NOTE: Must use map_put directly instead of dom_realm_set to avoid
// infinite recursion (dom_realm_set dispatches back here for DOM resources).
extern "C" Item dom_document_proxy_set_property(Item prop_name, Item value) {
    const char* prop = fn_to_cstr(prop_name);
    if (prop) {
        if (strcmp(prop, "title") == 0)
            return dom_document_set_title(_js_current_document ? _js_current_document
                : _js_main_document, value);
        if (strcmp(prop, "href") == 0 || strcmp(prop, "location") == 0 ||
            strcmp(prop, "hash") == 0 || strcmp(prop, "search") == 0 ||
            strcmp(prop, "pathname") == 0) {
            // full URL assignments may replace the document; fragment writes retain its history state.
            bool navigate_document = strcmp(prop, "href") == 0 || strcmp(prop, "location") == 0;
            return navigate_document ? dom_location_set_href(value)
                : js_history_set_location(value, strcmp(prop, "hash") == 0);
        }
        Item* cached = strcmp(prop, "defaultView") == 0 ? &js_document_default_view :
            strcmp(prop, "fonts") == 0 ? &js_document_fonts_value : nullptr;
        if (cached) {
            // host writes can precede wrapper creation; register before publishing into its root range.
            if (!dom_ensure_roots()) return ItemError;
            *cached = value;
            return value;
        }
        if (strcmp(prop, "cookie") == 0) {
            Item cookie_value = js_to_string(value);
            if (item_is_error(cookie_value)) return cookie_value;
            DomDocument* document = _js_current_document
                ? _js_current_document : _js_main_document;
            CookieJar* jar = dom_document_cookie_jar(document);
            const char* href = document && document->url ? url_get_href(document->url) : nullptr;
            if (!jar || !href) {
                return js_throw_named_error_text("SecurityError",
                    "document.cookie requires an active browsing session");
            }
            cookie_jar_store(jar, href, fn_to_cstr(cookie_value));
            return value;
        }
        if (strcmp(prop, "domain") == 0) {
            DomDocument* document = _js_current_document
                ? _js_current_document : _js_main_document;
            return dom_document_set_domain(document, value);
        }
        if (strcmp(prop, "designMode") == 0) {
            const char* mode = dom_to_attr_cstr(value);
            DomDocument* document = _js_current_document
                ? _js_current_document : _js_main_document;
            // This binding only performs IDL coercion. The behavior package
            // canonicalizes the string and chooses the host transition; an
            // unavailable package deliberately leaves native editing disabled.
            if (document && mode) dom_engine_set_design_mode(document, mode);
            return value;
        }
    }

    DomDocument* expando_doc = _js_current_document ? _js_current_document : _js_main_document;
    void* stub_v = dom_get_or_create_doc_node(expando_doc);
    if (!stub_v) return value;

    Item exp_map = expando_get_or_create_map((DomNode*)stub_v);
    if (exp_map.item == ITEM_NULL) return value;
    RootFrame roots(4);
    Rooted<Item> exp_map_root(roots, exp_map);
    Rooted<Item> prop_root(roots, prop_name);
    Rooted<Item> value_root(roots, value);
    Rooted<Item> document_root(roots, js_get_document_object_value());
    dom_realm_set(exp_map_root.get(), prop_root.get(), value_root.get());
    const char* handler_name = fn_to_cstr(prop_root.get());
    if (handler_name && handler_name[0] == 'o' && handler_name[1] == 'n') {
        // Document event attributes share the listener registry with addEventListener.
        dom_event_handler_property_set(document_root.get(), handler_name,
                                       (int)strlen(handler_name), value_root.get());
    }
    return value;
}

// ============================================================================
// Foreign Document Wrappers
// (document.implementation.createHTMLDocument / createDocument results)
// ============================================================================

// Wrap a DomDocument* as a foreign-doc Map for JS access.
// Cached so repeated calls for the same DomDocument* return the same wrapper
// (required for `===` identity comparisons). The registry grows with the
// document realm: page libraries commonly create more than a fixed handful.
struct ForeignDocCacheEntry {
    DomDocument* doc;
    uint64_t item;
    bool owns_doc;
    ForeignDocCacheEntry* next;
};

// iframe element -> foreign DomDocument* (lazy created on first access).
struct IframeContentEntry {
    DomElement* iframe;
    DomDocument* doc;
    bool owns_doc;
};
static const int IFRAME_CACHE_SIZE = 32;

// Wrapper identity and foreign-document ownership are document-realm state.
// Calls below use this direct capsule after their normal JS/host entry bind.
struct DomPendingImageEvent {
    DomPendingImageEvent* next;
    DomElement* image;
    DomDocument* document;
    DomNodeRef ref;
    bool loaded;
};
struct DomPendingLoadDocument;
struct JsDomForeignDocumentRuntimeState {
    ForeignDocCacheEntry* foreign_doc_cache = nullptr;
    int foreign_doc_cache_count = 0;
    IframeContentEntry iframe_cache[IFRAME_CACHE_SIZE] = {};
    int iframe_cache_count = 0;
    int64_t published_frame_count = 0;
    DomElement* pending_iframe_loads[16] = {};
    DomNodeRef pending_iframe_refs[16] = {};
    DomDocument* pending_iframe_docs[16] = {};
    int pending_iframe_load_count = 0;
    DomPendingImageEvent* pending_images = nullptr;
    int pending_image_load_count = 0;
    bool iframe_load_drain_scheduled = false;
    DomPendingLoadDocument* pending_load_documents = nullptr;
};
struct DomPendingLoadDocument : DomDocumentResourceData {
    JsDomForeignDocumentRuntimeState* state;
    DomDocument* document;
    DomPendingLoadDocument* next;
};
static void dom_foreign_document_capsule_destroy(void* capsule);
static const ContextCapsuleOps dom_foreign_document_capsule_ops = {
    "js-dom-foreign-document", CONTEXT_CAPSULE_LIFETIME_REALM,
    sizeof(JsDomForeignDocumentRuntimeState), NULL, NULL,
    dom_foreign_document_capsule_destroy
};



JS_FORWARD_STATIC_EXPRESSION(JsDomForeignDocumentRuntimeState*,
    dom_foreign_document_state_get, (),
    (js_active_runtime_state ? (JsDomForeignDocumentRuntimeState*)context_capsule(context, CONTEXT_CAPSULE_DOM_FOREIGN_DOCUMENT) : nullptr))
JS_FORWARD_STATIC_EXPRESSION(bool, dom_foreign_document_state_ensure, (),
    (js_active_runtime_state && context_capsule_ensure(context,
        CONTEXT_CAPSULE_DOM_FOREIGN_DOCUMENT, &dom_foreign_document_capsule_ops) != nullptr))

#define dom_foreign_document_rt_state ((JsDomForeignDocumentRuntimeState*)context_capsule(context, CONTEXT_CAPSULE_DOM_FOREIGN_DOCUMENT))
#define s_foreign_doc_cache (dom_foreign_document_rt_state->foreign_doc_cache)
#define s_foreign_doc_cache_count (dom_foreign_document_rt_state->foreign_doc_cache_count)
#define s_iframe_cache (dom_foreign_document_rt_state->iframe_cache)
#define s_iframe_cache_count (dom_foreign_document_rt_state->iframe_cache_count)
#define s_pending_iframe_loads (dom_foreign_document_rt_state->pending_iframe_loads)
#define s_pending_iframe_refs (dom_foreign_document_rt_state->pending_iframe_refs)
#define s_pending_iframe_docs (dom_foreign_document_rt_state->pending_iframe_docs)
#define s_pending_iframe_load_count (dom_foreign_document_rt_state->pending_iframe_load_count)
#define s_pending_images (dom_foreign_document_rt_state->pending_images)
#define s_pending_image_load_count (dom_foreign_document_rt_state->pending_image_load_count)
#define s_iframe_load_drain_scheduled (dom_foreign_document_rt_state->iframe_load_drain_scheduled)



extern "C" bool dom_doc_has_browsing_context(void* doc) {
    return doc && ((DomDocument*)doc)->has_browsing_context;
}
extern "C" void dom_doc_mark_has_browsing_context(void* doc) {
    if (doc) ((DomDocument*)doc)->has_browsing_context = true;
}

static IframeContentEntry* lookup_iframe_entry(DomElement* iframe) {
    if (!dom_foreign_document_state_get()) return nullptr;
    for (int i = 0; i < s_iframe_cache_count; i++) {
        if (s_iframe_cache[i].iframe == iframe) return &s_iframe_cache[i];
    }
    return NULL;
}

static void reset_foreign_document_cache() {
    if (!dom_foreign_document_state_get()) return;
    ForeignDocCacheEntry* entry = s_foreign_doc_cache;
    while (entry) {
        ForeignDocCacheEntry* next = entry->next;
        heap_unregister_gc_root(&entry->item);
        if (entry->owns_doc && entry->doc != _js_main_document) {
            free_document(entry->doc);
        }
        mem_free(entry);
        entry = next;
    }
    s_foreign_doc_cache = nullptr;
    s_foreign_doc_cache_count = 0;

    for (int i = 0; i < s_iframe_cache_count; i++) {
        if (s_iframe_cache[i].owns_doc) {
            DomDocument* doc = s_iframe_cache[i].doc;
            if (doc && doc != _js_main_document) free_document(doc);
        }
        s_iframe_cache[i].iframe = nullptr;
        s_iframe_cache[i].doc = nullptr;
        s_iframe_cache[i].owns_doc = false;
    }
    s_iframe_cache_count = 0;

}
static bool dom_retains_adopted_document(DomDocument* owner,
                                           DomDocument* target) {
    if (owner == target) return true;
    for (DomDocumentResource* resource = owner->resources; resource;
         resource = resource->next) {
        if (resource->destroy == free_document_resource &&
            dom_retains_adopted_document((DomDocument*)resource->data, target)) {
            return true;
        }
    }
    return false;
}

static bool dom_transfer_document_storage(DomDocument* source,
                                             DomDocument* destination) {
    if (!dom_foreign_document_state_get()) return true;
    if (!source || !destination || source == destination ||
        source == _js_main_document) {
        return true;
    }

    ForeignDocCacheEntry* foreign_owner = nullptr;
    IframeContentEntry* iframe_owner = nullptr;
    for (ForeignDocCacheEntry* entry = s_foreign_doc_cache; entry;
         entry = entry->next) {
        if (entry->doc == source && entry->owns_doc) {
            foreign_owner = entry;
            break;
        }
    }
    for (int i = 0; i < s_iframe_cache_count; i++) {
        if (s_iframe_cache[i].doc == source && s_iframe_cache[i].owns_doc) {
            iframe_owner = &s_iframe_cache[i];
            break;
        }
    }
    if (!foreign_owner && !iframe_owner) return true;

    // If the source already retains the destination's storage, the source's
    // existing owner keeps both arenas alive; a reverse edge would leak them.
    if (dom_retains_adopted_document(source, destination)) return true;

    if (!dom_document_add_resource(destination, source,
                                   free_document_resource)) {
        log_error("dom_adopt: failed to retain source document storage");
        return false;
    }
    if (foreign_owner) foreign_owner->owns_doc = false;
    if (iframe_owner) iframe_owner->owns_doc = false;
    return true;
}

static bool dom_prepare_cross_document_insertion(DomNode* node,
                                                    DomElement* parent) {
    if (!node || !parent || !parent->doc) return false;
    DomDocument* source = dom_node_ancestor_document(node);
    DomDocument* destination = parent->doc;
    if (!source || source == destination) return true;
    DocState* destination_state = destination->state;
    if (source->state && !destination_state) {
        destination_state = dom_engine_document_ensure_state(destination, "dom_adopt_range");
        if (!destination_state) return false;
    }
    // A main-document mutation record can still pin a moved node when the
    // script cache closes. Its final release reads the new owner's registry.
    // Keep a provisional destination with the main document in that direction.
    if (source == _js_main_document) {
        if (!dom_transfer_document_storage(destination, source)) return false;
    } else if (!dom_transfer_document_storage(source, destination)) return false;
    if (node->parent && !dom_detach_dom_node(node)) return false;
    if (!dom_adopt_detached_subtree(source, destination, node)) return false;
    if (source->state) dom_engine_range_adopt_subtree(source->state, destination_state, node);
    return true;
}

static Item wrap_foreign_doc_owned(DomDocument* doc, bool owns_doc) {
    if (!dom_foreign_document_state_ensure()) return ItemNull;
    // Look up cache first.
    for (ForeignDocCacheEntry* entry = s_foreign_doc_cache; entry;
         entry = entry->next) {
        if (entry->doc == doc) {
            if (!owns_doc) entry->owns_doc = false;
            return (Item){.item = entry->item};
        }
    }
    DomNode* node = (DomNode*)dom_get_or_create_doc_node(doc);
    Item it = node ? radiant_dom_wrap_node(node) : ItemNull;
    if (get_type_id(it) != LMD_TYPE_VELMT) return ItemNull;
    // Borrowed browsing contexts use the node cache's weak identity. A second
    // strong root would keep a detached frame alive until the outer realm closed.
    virtual_host_set(it, radiant_dom_foreign_document_host_type(), node);
    if (!owns_doc) return it;
    ForeignDocCacheEntry* entry = (ForeignDocCacheEntry*)mem_calloc(
        1, sizeof(ForeignDocCacheEntry), MEM_CAT_JS_RUNTIME);
    if (!entry) {
        log_error("dom-foreign-document: failed to retain document wrapper");
        return ItemNull;
    }
    entry->doc = doc;
    entry->item = it.item;
    entry->owns_doc = owns_doc;
    entry->next = s_foreign_doc_cache;
    s_foreign_doc_cache = entry;
    s_foreign_doc_cache_count++;
    heap_register_gc_root(&entry->item);
    return it;
}
JS_FORWARD_STATIC_ITEM(wrap_foreign_doc, (DomDocument* doc), wrap_foreign_doc_owned, (doc, true))

// Returns the foreign-doc wrapper for `doc` if one exists, else ItemNull.
static Item lookup_foreign_doc_wrapper(DomDocument* doc) {
    if (!doc) return ItemNull;
    Item wrapper = dom_cached_node_wrapper(doc->js.doc_node);
    if (virtual_host_type(wrapper) == radiant_dom_foreign_document_host_type()) return wrapper;
    if (doc != _js_main_document && doc != _js_current_document &&
            (doc->embedding_document || doc->retired_frame_owner) && doc->has_browsing_context) {
        // A live child node can observe its document again after the old
        // wrapper is collected. Recreate the same foreign-document surface.
        return wrap_foreign_doc_owned(doc, false);
    }
    return ItemNull;
}

static Item dom_owner_document_from_node(DomNode* node) {
    DomDocument* owner = dom_node_ancestor_document(node);
    if (owner && owner != _js_current_document) {
        Item wrapper = lookup_foreign_doc_wrapper(owner);
        if (wrapper.item != ITEM_NULL) return wrapper;
    }
    return js_get_document_object_value();
}

static Item dom_parent_element_or_null(DomNode* node) {
    DomNode* parent = dom_source_parent(node);
    if (parent && parent->is_element()) {
        DomElement* elem = parent->as_element();
        // Document and fragment nodes reuse DomElement storage but cannot be
        // exposed through the Element-only parentElement relation.
        if (elem && elem->tag_name() && elem->tag_name()[0] != '#') {
            return dom_wrap_element(elem);
        }
    }
    return ItemNull;
}

static Item dom_document_get_property_for(DomDocument* doc_arg, Item prop_name);
static Item doc_to_proxy_item(DomDocument* doc);
extern "C" Item dom_document_proxy_set_property(Item prop_name, Item value);

static Item dom_parent_node_or_null(DomNode* node) {
    DomNode* parent = dom_source_parent(node);
    if (parent) return dom_wrap_element((void*)parent);
    // The document element has no DomNode parent, but per DOM 4.4 its parent is
    // the Document. Answer the document node, so a walk upward terminates at the
    // document rather than at <html> -- which is what made root_node and
    // getRootNode() disagree between the two doors (ESO93).
    if (node && node->is_element()) {
        DomDocument* doc = ((DomElement*)node)->doc;
        if (doc && doc->root == (DomElement*)node) {
            // Whichever object this realm calls the Document is the one that
            // must come back, or `documentElement.parentNode === document`
            // fails -- it did, briefly, when this always answered the node
            // while JS's `document` was still the proxy (ESO101). Inside a
            // realm that is the document object; outside one, where there is
            // no such object, it is the document node, which answers the same
            // Document and Node properties.
            if (dom_realm_active()) {
                Item document_object = doc_to_proxy_item(doc);
                if (get_type_id(document_object) != LMD_TYPE_NULL &&
                        get_type_id(document_object) != LMD_TYPE_UNDEFINED) {
                    return document_object;
                }
            }
            void* doc_node = dom_get_or_create_doc_node(doc);
            if (doc_node) return dom_wrap_element(doc_node);
        }
    }
    return ItemNull;
}
JS_FORWARD_ITEM(dom_owner_document_for_node, (void* node_ptr), dom_owner_document_from_node, ((DomNode*)node_ptr))

// Build a minimal HTML document tree:
//   <html>
//     <head><title>$title</title></head>
//     <body></body>
//   </html>
// The doc shares the current document's Input* so MarkBuilder can allocate
// Lambda Element backing objects from the same pool.
static DomDocument* create_foreign_html_doc(const char* title) {
    Input* input = _js_current_document ? _js_current_document->input : nullptr;
    if (!input) {
        log_error("create_foreign_html_doc: no current document Input available");
        return nullptr;
    }
    DomDocument* fd = dom_document_create(input);
    if (!fd) return nullptr;
    fd->page_kind = DOM_PAGE_KIND_HTML;
    // This document borrows its creator's Input and must not release it.
    dom_document_borrow_input_resources(fd);

    // Build the html/head/title/body tree using MarkBuilder for the Lambda
    // Element backings, then wrap each in a DomElement bound to the foreign doc.
    auto build_dom_elem = [&](const char* tag, Element*& out_elem) -> DomElement* {
        MarkBuilder builder(input);
        Item item = builder.element(tag).final();
        out_elem = item.element;
        return dom_element_create(fd, tag, out_elem);
    };

    Element* html_e = nullptr;
    DomElement* html_dom = build_dom_elem("html", html_e);
    if (!html_dom) return fd;

    Element* head_e = nullptr;
    DomElement* head_dom = build_dom_elem("head", head_e);

    Element* body_e = nullptr;
    DomElement* body_dom = build_dom_elem("body", body_e);

    Element* title_e = nullptr;
    DomElement* title_dom = build_dom_elem("title", title_e);

    if (head_dom && title_dom) {
        head_dom->append_child(title_dom);
        if (title && *title) {
            DomText* tnode = DomText::create_copy(title, strlen(title), title_dom);
            if (tnode) title_dom->append_child(tnode);
        }
    }
    if (html_dom && head_dom) html_dom->append_child(head_dom);
    if (html_dom && body_dom) html_dom->append_child(body_dom);
    fd->root = lam::up(html_dom);
    return fd;
}

static void clear_element_children_for_navigation(DomElement* elem) {
    if (!elem) return;
    while (elem->first_child) {
        DomNode* child = elem->first_child;
        dom_pre_remove(child);
        elem->remove_child(child);
    }
}

static void append_iframe_srcdoc_to_document(DomElement* iframe,
                                             DomDocument* doc) {
    if (!iframe || !doc || !doc->root) return;
    const char* srcdoc = iframe->get_attribute("srcdoc");
    if (!srcdoc || !*srcdoc) return;
    DomElement* body = dom_document_body_element(doc);
    if (!body || !doc->node_arena) return;

    Html5Parser* parser = dom_create_fragment_parser(doc);
    Html5ParserScope parser_scope(parser);
    if (!parser) return;
    parser->allow_declarative_shadow_roots = true;
    html5_fragment_parse(parser, srcdoc);
    Element* body_elem = html5_fragment_get_body(parser);
    if (!body_elem) return;
    for (int64_t i = 0; i < body_elem->length; i++) {
        DomNode* child = dom_build_fragment_node(body_elem->items[i], doc, body);
        if (child) ((DomNode*)body)->append_child(child);
    }
}

static void replace_iframe_srcdoc_document(DomElement* iframe,
                                            DomDocument* doc) {
    if (!iframe || !doc) return;
    // An embedded document loaded through src must remain intact; only the
    // presence of the srcdoc attribute selects the replacement navigation.
    if (!iframe->get_attribute("srcdoc")) return;
    DomElement* body = dom_document_body_element(doc);
    if (!body) return;
    // Parsed iframes can already own an empty embedded document before a
    // later srcdoc assignment; appending without replacing left queries in
    // that browsing context pointed at the stale document body.
    clear_element_children_for_navigation(body);
    append_iframe_srcdoc_to_document(iframe, doc);
}

// Public: create a foreign HTML document, return wrapped Item.
extern "C" Item js_create_foreign_html_doc(const char* title) {
    DomDocument* fd = create_foreign_html_doc(title ? title : "");
    if (!fd) return ItemNull;
    return wrap_foreign_doc(fd);
}

// native construction must retain the receiver carrying DOMParser's
// prototype; returning another object would discard parseFromString.
JS_FORWARD_ITEM(dom_parser_constructor, (void), make_js_undefined, ())

static Element* dom_parser_xml_document_element(Input* input) {
    if (!input || get_type_id(input->root) != LMD_TYPE_ELEMENT) return nullptr;
    Element* wrapper = input->root.element;
    if (!wrapper) return nullptr;

    Element* document_element = nullptr;
    for (int64_t i = 0; i < wrapper->length; i++) {
        Item child = wrapper->items[i];
        if (get_type_id(child) != LMD_TYPE_ELEMENT || !child.element ||
            !child.element->type) {
            continue;
        }
        TypeElmt* type = (TypeElmt*)child.element->type;
        const char* tag_name = type->name.str;
        if (!tag_name || tag_name[0] == '?' || tag_name[0] == '!' ||
            strncmp(tag_name, "!--", 3) == 0) {
            continue;
        }
        // XML documents have one document element. Rejecting multiple roots
        // here makes DOMParser expose parsererror instead of silently turning
        // malformed markup into an arbitrary DOM subtree.
        if (document_element) return nullptr;
        document_element = child.element;
    }
    return document_element;
}

// DOMParser reports XML parse failures through a document containing a
// parsererror element, which lets callers use normal DOM inspection.
JS_FORWARD_STATIC_ITEM(dom_parser_error_document, (void),
    js_create_foreign_xml_doc, ("parsererror"))

static Item dom_parser_parse_xml(const char* source, bool response = false) {
    Input* parent_input = _js_current_document ? _js_current_document->input : nullptr;
    if (!parent_input || !parent_input->pool) return ItemNull;

    Input* xml_input = Input::create(parent_input->pool, nullptr, parent_input);
    if (!xml_input) return ItemNull;
    XmlParseOptions options = {};
    options.require_well_formed = response;
    options.require_namespaces = response;
    options.preserve_whitespace = response;
    options.allow_inert_doctype = response;
    parse_xml_with_options(xml_input, source, response ? &options : nullptr);

    Element* xml_root = dom_parser_xml_document_element(xml_input);
    if (!xml_root) {
        input_release_document_resources(xml_input);
        // XHR reports invalid XML as null. DOMParser returns a parsererror document.
        return response ? ItemNull : dom_parser_error_document();
    }

    DomDocument* xml_document = dom_document_create(xml_input);
    if (!xml_document) return ItemNull;
    xml_document->xml_document = true;
    DomElement* dom_root = build_dom_tree_from_element(xml_root, xml_document, nullptr);
    if (!dom_root) {
        free_document(xml_document);
        return response ? ItemNull : dom_parser_error_document();
    }
    xml_document->root = lam::up(dom_root);
    return wrap_foreign_doc(xml_document);
}

static Item dom_parse_html_document(const char* source, bool declarative) {
    Input* parent = _js_current_document ? _js_current_document->input : nullptr;
    if (!parent) return ItemNull;
    Input* input = Input::create(parent->pool, nullptr, parent);
    if (!input) return ItemNull;
    // HTML DOM construction requires the parser's embedded node storage.
    input->ui_mode = true;
    Html5ParseOptions options = {.scripting_disabled = true, .allow_declarative_shadow_roots = declarative};
    // DOMParser parses a document: a body-fragment parse relocates head metadata
    // into body and prevents navigation consumers from merging titles/assets.
    Element* parsed = html5_parse_ex(input, source, &options);
    if (!parsed) return ItemNull;
    input->root = (Item){.element = parsed};
    Element* html = get_html_root_element(input);
    if (!html) return ItemNull;
    DomDocument* document = dom_document_create(input);
    if (!document) return ItemNull;
    document->page_kind = DOM_PAGE_KIND_HTML;
    document->scripting_disabled = true;
    DomElement* root = build_dom_tree_from_element(html, document, nullptr);
    if (!root) { free_document(document); return ItemNull; }
    document->root = lam::up(root);
    dom_set_fragment_script_state(root, DomFragmentScriptMode::inert);
    return wrap_foreign_doc(document);
}

Item dom_parse_response_document(const char* source, bool xml) {
    return xml ? dom_parser_parse_xml(source, true) : dom_parse_html_document(source, false);
}

extern "C" Item dom_parser_parse_from_string(Item source_item, Item type_item) {
    const char* source = fn_to_cstr(source_item);
    const char* type = fn_to_cstr(type_item);
    if (!source) source = "";
    if (!type || str_icmp_cstr(type, "text/html") == 0)
        return dom_parse_html_document(source, false);
    if (str_icmp_cstr(type, "text/xml") == 0 ||
        str_icmp_cstr(type, "application/xml") == 0 ||
        str_icmp_cstr(type, "image/svg+xml") == 0 ||
        str_icmp_cstr(type, "application/xhtml+xml") == 0)
        return dom_parser_parse_xml(source);
    return dom_raise_type_error("Unsupported DOMParser MIME type");
}

static Item dom_check_unsafe_html_options(Item options) {
    if (options.item == ITEM_NULL || is_js_undefined(options)) return make_js_undefined();
    if (!js_is_object_value(options)) return dom_raise_type_error("HTML options must be an object");
    Item sanitizer = dom_realm_get_cstr(options, "sanitizer");
    JS_RETURN_IF_ERROR(sanitizer);
    return is_js_undefined(sanitizer) ? make_js_undefined() :
        dom_raise_type_error("HTML sanitizer options are unsupported");
}

Item dom_parse_html_unsafe(Item markup, Item options) {
    JS_ROOTS(roots, source, markup, dictionary, options);
    source.set(js_to_string(source.get()));
    JS_RETURN_IF_ERROR(source.get());
    JS_RETURN_IF_ERROR(dom_check_unsafe_html_options(dictionary.get()));
    return dom_parse_html_document(fn_to_cstr(source.get()), true);
}


// iframe.contentDocument / contentWindow accessors.
// Both currently return the same wrapped foreign HTML document. The foreign
// doc is marked as having a browsing context so its defaultView/getSelection
// resolve normally. dom_document_get_property maps "document" / "defaultView"
// back to the same wrapper so identity comparisons hold.
extern "C" Item dom_iframe_get_content_document(DomElement* iframe) {
    if (!iframe || !dom_foreign_document_state_ensure()) return ItemNull;
    IframeContentEntry* e = lookup_iframe_entry(iframe);
    DomDocument* loaded = iframe->embed ? dom_engine_embed_property(iframe)->doc : nullptr;
    if (loaded) {
        if (e) {
            // Transfer a provisional about:blank owner once. The renderer
            // holds the committed child directly on the iframe.
            if (e->doc != loaded && !dom_transfer_document_storage(e->doc, loaded)) return ItemNull;
            *e = s_iframe_cache[--s_iframe_cache_count];
            s_iframe_cache[s_iframe_cache_count] = {};
        }
        dom_doc_mark_has_browsing_context(loaded);
        return wrap_foreign_doc_owned(loaded, false);
    }
    if (!e) {
        DomDocument* doc = create_foreign_html_doc("");
        if (!doc) return ItemNull;
        dom_doc_mark_has_browsing_context(doc);
        // Hydrate the iframe document from srcdoc so DOM queries resolve
        // inside the browsing context.
        replace_iframe_srcdoc_document(iframe, doc);
        if (s_iframe_cache_count < IFRAME_CACHE_SIZE) {
            s_iframe_cache[s_iframe_cache_count].iframe = iframe;
            s_iframe_cache[s_iframe_cache_count].doc = doc;
            s_iframe_cache[s_iframe_cache_count].owns_doc = true;
            s_iframe_cache_count++;
        }
        // The iframe cache owns this browsing-context document; the wrapper
        // cache only preserves identity and must not duplicate that ownership.
        return wrap_foreign_doc_owned(doc, false);
    }
    // Repeated reads borrow the same provisional document from the iframe cache.
    return wrap_foreign_doc_owned(e->doc, false);
}
JS_FORWARD_ITEM(dom_iframe_get_content_window, (DomElement* iframe), dom_iframe_get_content_document, (iframe))

Item dom_window_top() {
    DomDocument* document = _js_main_document;
    DomDocument* top = document;
    while (dom_document_embedding_element(top)) top = top->embedding_document;
    if (top == document) return js_get_global_this();

    // The existing foreign window wrapper exposes the document. Only a shared
    // tuple origin can use it, and it never carries the ancestor's JS heap.
    const char* origin = url_get_origin(document->url);
    const char* top_origin = url_get_origin(top->url);
    if (!origin || !top_origin || !strcmp(origin, "null") || strcmp(origin, top_origin)) return ItemNull;
    return wrap_foreign_doc_owned(top, false);
}

static void dom_collect_frame_windows(DomElement* elem, Item frames) {
    if (!elem) return;
    if (elem->tag_name() && strcmp(elem->tag_name(), "iframe") == 0) {
        js_array_push(frames, dom_iframe_get_content_window(elem));
    }
    DomNode* child = elem->first_child;
    while (child) {
        if (child->is_element()) {
            dom_collect_frame_windows(child->as_element(), frames);
        }
        child = child->next_sibling;
    }
}

// The walk that finds the frame windows is a DOM tree question; publishing the
// result as window.frames/length is realm shape, so the two are split and the
// installer in js_dom_realm.cpp calls this for the array.
extern "C" Item dom_collect_frame_windows_array(void) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    // child window wrappers allocate before the collection reaches its realm root.
    Rooted<Item> frames(roots, js_array_new(0));
    DomDocument* doc = _js_main_document ? _js_main_document : _js_current_document;
    if (doc && doc->root) {
        dom_collect_frame_windows(doc->root, frames.get());
    }
    return frames.get();
}

extern "C" int64_t dom_update_window_frame_count(int64_t count) {
    if (!dom_foreign_document_state_ensure()) return 0;
    auto* state = dom_foreign_document_rt_state;
    int64_t previous = state->published_frame_count;
    state->published_frame_count = count;
    return previous;
}


// ---------------------------------------------------------------------------
// Stage 4C Phase B: window.prompt() with a harness-settable response queue.
// Headless `lambda.exe view` has no dialog UI, so event_sim seeds answers via
// dom_window_dialog_push_response() (the `set_prompt` event); each prompt() call
// dequeues one. A NULL response models pressing Cancel → JS null. This lets
// script editors that gate on window.prompt (link URL, mention name) run
// end-to-end. FIFO; context-owned with the document realm.
// ---------------------------------------------------------------------------
struct DomPromptResponse {
    char* value;
};

#define s_prompt_responses (js_runtime_state.dom.prompt_responses)

static void dom_window_dialog_response_destroy(DomPromptResponse* response) {
    if (!response) return;
    mem_free(response->value);
    mem_free(response);
}

extern "C" void dom_window_dialog_push_response(const char* value) {
    if (!js_active_runtime_state) return;
    if (!s_prompt_responses) s_prompt_responses = arraylist_new(8);
    DomPromptResponse* response = (DomPromptResponse*)mem_calloc(1,
        sizeof(DomPromptResponse), MEM_CAT_JS_RUNTIME);
    if (!response || !s_prompt_responses ||
            !arraylist_append(s_prompt_responses, response)) {
        mem_free(response);
        return;
    }
    if (value) {
        response->value = mem_strdup(value, MEM_CAT_JS_RUNTIME);
        if (!response->value) {
            arraylist_remove(s_prompt_responses, s_prompt_responses->length - 1);
            mem_free(response);
        }
    }
}

extern "C" void dom_window_dialog_reset(void) {
    if (!js_active_runtime_state) return;
    if (s_prompt_responses) {
        for (int i = 0; i < s_prompt_responses->length; i++) {
            dom_window_dialog_response_destroy(
                (DomPromptResponse*)arraylist_get(s_prompt_responses, i));
        }
        arraylist_free(s_prompt_responses);
        s_prompt_responses = NULL;
    }
}

// window.prompt(message, default) — positional args (unused); returns the next
// seeded response as a JS string, or null (empty queue / seeded Cancel).
extern "C" Item dom_window_prompt(Item message_item, Item default_item) {
    (void)message_item; (void)default_item;
    if (!js_active_runtime_state) return ItemNull;
    if (!s_prompt_responses || s_prompt_responses->length == 0) return ItemNull;
    DomPromptResponse* response = (DomPromptResponse*)arraylist_get(s_prompt_responses, 0);
    arraylist_remove(s_prompt_responses, 0);
    if (!response || !response->value) {
        dom_window_dialog_response_destroy(response);
        return ItemNull;  // seeded Cancel
    }
    Item out = js_name_item(response->value);
    dom_window_dialog_response_destroy(response);
    return out;
}

#undef s_prompt_responses

// [dom_install_window_dialog_globals moved to lambda/js/js_dom_realm.cpp]

// ----------------------------------------------------------------------------
// Iframe `load` event synthesis. After an <iframe> is inserted into the
// document tree, the HTML spec requires firing a `load` event on it once
// its (possibly blank) document is loaded. WPT tests like Document-open.html
// gate their async work on `iframe.onload`. We schedule a setTimeout(0)
// drain that fires `load` on each pending iframe in insertion order.
// ----------------------------------------------------------------------------
static void _dispatch_pending_load(DomElement* element, DomDocument* owner_doc,
                                   DomNodeRef ref, const char* type="load") {
    if (element && ref.address == element) {
        dom_dispatch_resource_event(element, type);
    }
    if (owner_doc && ref.address) {
        dom_node_unpin(owner_doc, ref, DOM_NODE_PIN_EVENT_QUEUE);
    }
}

static Item _iframe_load_drain(Item this_val, Item* args, int argc) {
    (void)this_val; (void)args; (void)argc;
    if (!dom_foreign_document_state_get()) return ItemNull;
    int n = s_pending_iframe_load_count;
    s_pending_iframe_load_count = 0;
    s_iframe_load_drain_scheduled = false;
    DomDocument* sweep_docs[16] = {};
    int sweep_doc_count = 0;
    for (int i = 0; i < n; i++) {
        DomElement* ifr = s_pending_iframe_loads[i];
        s_pending_iframe_loads[i] = nullptr;
        DomDocument* owner_doc = s_pending_iframe_docs[i];
        DomNodeRef ref = s_pending_iframe_refs[i];
        s_pending_iframe_docs[i] = nullptr;
        s_pending_iframe_refs[i] = {nullptr, 0};
        if (!ifr) continue;
        _dispatch_pending_load(ifr, owner_doc, ref);
        bool known = false;
        for (int d = 0; d < sweep_doc_count; d++) {
            if (sweep_docs[d] == owner_doc) {
                known = true;
                break;
            }
        }
        if (owner_doc && !known) sweep_docs[sweep_doc_count++] = owner_doc;
    }
    // detach the current batch: handlers may enqueue another source while this one dispatches.
    DomPendingImageEvent* images=s_pending_images;
    s_pending_images=nullptr;s_pending_image_load_count=0;
    while(images) {
        auto* event=images;images=event->next;
        _dispatch_pending_load(event->image,event->document,event->ref,event->loaded?"load":"error");
        dom_retire_sweep(event->document);mem_free(event);
    }
    for (int i = 0; i < sweep_doc_count; i++) dom_retire_sweep(sweep_docs[i]);
    return ItemNull;
}

static void destroy_pending_load_document(DomDocumentResourceData* data) {
    auto* held = (DomPendingLoadDocument*)data;
    auto* state = held->state;
    // either owner can retire first; use the stored capsule without rebinding TLS (D6.4.1).
    DomPendingLoadDocument** document_link = &state->pending_load_documents;
    while (*document_link && *document_link != held) document_link = &(*document_link)->next;
    if (*document_link) *document_link = held->next;
    int kept = 0;
    for (int i = 0; i < state->pending_iframe_load_count; i++) {
        if (state->pending_iframe_docs[i] == held->document) {
            dom_node_unpin(held->document, state->pending_iframe_refs[i], DOM_NODE_PIN_EVENT_QUEUE);
        } else {
            state->pending_iframe_loads[kept] = state->pending_iframe_loads[i];
            state->pending_iframe_refs[kept] = state->pending_iframe_refs[i];
            state->pending_iframe_docs[kept++] = state->pending_iframe_docs[i];
        }
    }
    for (int i = kept; i < state->pending_iframe_load_count; i++) {
        state->pending_iframe_loads[i] = nullptr;
        state->pending_iframe_refs[i] = {nullptr, 0};
        state->pending_iframe_docs[i] = nullptr;
    }
    state->pending_iframe_load_count = kept;
    DomPendingImageEvent** image_link = &state->pending_images;
    while (*image_link) {
        DomPendingImageEvent* event = *image_link;
        if (event->document != held->document) {
            image_link = &event->next;
            continue;
        }
        *image_link = event->next;
        dom_node_unpin(held->document, event->ref, DOM_NODE_PIN_EVENT_QUEUE);
        state->pending_image_load_count--;
        mem_free(event);
    }
    mem_free(held);
}

static bool retain_pending_load_document(DomDocument* document) {
    auto* state = dom_foreign_document_rt_state;
    for (auto* held = state->pending_load_documents; held; held = held->next)
        if (held->document == document) return true;
    auto* held = (DomPendingLoadDocument*)mem_calloc(
        1, sizeof(DomPendingLoadDocument), MEM_CAT_JS_RUNTIME);
    if (!held) return false;
    held->state = state;
    held->document = document;
    // queued native pins must detach before either the document registry or evaluator retires (D6.3.3).
    if (!dom_document_add_resource(document, held, destroy_pending_load_document, context)) {
        mem_free(held);
        return false;
    }
    held->next = state->pending_load_documents;
    state->pending_load_documents = held;
    return true;
}

static void _schedule_iframe_load(DomElement* iframe) {
    if (!iframe || !dom_foreign_document_state_ensure()) return;
    for (int i = 0; i < s_pending_iframe_load_count; i++) {
        if (s_pending_iframe_loads[i] == iframe) return;
    }
    if (s_pending_iframe_load_count >= 16) return;
    DomNodeRef ref = dom_node_ref((DomNode*)iframe);
    if (!iframe->doc || !dom_node_ref_validate(iframe->doc, ref) ||
        !retain_pending_load_document(iframe->doc) ||
        !dom_node_pin(iframe->doc, ref, DOM_NODE_PIN_EVENT_QUEUE)) return;
    int pending_index = s_pending_iframe_load_count++;
    s_pending_iframe_loads[pending_index] = iframe;
    s_pending_iframe_refs[pending_index] = ref;
    s_pending_iframe_docs[pending_index] = iframe->doc;
    if (!s_iframe_load_drain_scheduled) {
        s_iframe_load_drain_scheduled = true;
        Item cb = js_new_native_this_span_function(_iframe_load_drain);
        dom_schedule_task(cb);
    }
}

extern "C" void dom_iframe_navigation_complete(void* iframe) {
    _schedule_iframe_load((DomElement*)iframe);
}

extern "C" void dom_dispatch_pending_resource_loads() {
    // the parent load boundary drains completed child loads before window.load.
    _iframe_load_drain(ItemNull, nullptr, 0);
}

extern "C" void dom_queue_resource_completion(void* image_pointer, bool loaded) {
    DomElement* image = (DomElement*)image_pointer;
    if (!image || !dom_foreign_document_state_ensure()) return;
    DomPendingImageEvent** tail=&s_pending_images;
    while(*tail) {
        if((*tail)->image==image) {(*tail)->loaded=loaded;return;}
        tail=&(*tail)->next;
    }
    DomNodeRef ref=dom_node_ref(image);
    if(!image->doc||!dom_node_ref_validate(image->doc,ref)) return;
    auto* event=(DomPendingImageEvent*)mem_calloc(1,sizeof(DomPendingImageEvent),MEM_CAT_JS_RUNTIME);
    if(!event) return;
    if (!retain_pending_load_document(image->doc) ||
        !dom_node_pin(image->doc, ref, DOM_NODE_PIN_EVENT_QUEUE)) {mem_free(event);return;}
    event->image=image;event->document=image->doc;event->ref=ref;event->loaded=loaded;
    *tail=event;s_pending_image_load_count++;
    if(!s_iframe_load_drain_scheduled) {
        s_iframe_load_drain_scheduled=true;
        Item callback=js_new_native_this_span_function(_iframe_load_drain);dom_schedule_task(callback);
    }
}

extern "C" void dom_queue_image_completion(void* image_pointer, bool loaded) {
    dom_queue_resource_completion(image_pointer, loaded);
}

static void reset_pending_iframe_loads() {
    auto* state = dom_foreign_document_state_get();
    if (!state) return;
    while (state->pending_load_documents) {
        auto* held = state->pending_load_documents;
        dom_document_release_resource(held->document, held);
    }
    memset(s_pending_iframe_loads, 0, sizeof(s_pending_iframe_loads));
    memset(s_pending_iframe_refs, 0, sizeof(s_pending_iframe_refs));
    memset(s_pending_iframe_docs, 0, sizeof(s_pending_iframe_docs));
    s_pending_iframe_load_count = 0;
    s_pending_image_load_count = 0;
    s_iframe_load_drain_scheduled = false;
}

extern "C" void dom_after_srcdoc_set(void* dom_elem) {
    // srcdoc writes mutate an iframe's nested document asynchronously.
    DomElement* iframe = (DomElement*)dom_elem;
    IframeContentEntry* entry = lookup_iframe_entry(iframe);
    DomDocument* doc = entry ? entry->doc
        : (iframe && iframe->embed ? dom_engine_embed_property(iframe)->doc : nullptr);
    // Rendered iframes navigate as full documents during layout; only detached
    // browsing contexts need the fragment hydration fallback.
    if (doc && !doc->view_tree) replace_iframe_srcdoc_document(iframe, doc);
    _schedule_iframe_load(iframe);
}

static DomElement* dom_find_iframe_by_name(DomNode* node, const char* target_name) {
    while (node) {
        if (node->is_element()) {
            DomElement* elem = node->as_element();
            if (view_is_document_frame(elem)) {
                const char* name = elem->get_attribute("name");
                if (name && strcmp(name, target_name) == 0) {
                    return elem;
                }
            }
            DomElement* found = dom_find_iframe_by_name(elem->first_child, target_name);
            if (found) return found;
        }
        node = node->next_sibling;
    }
    return nullptr;
}

extern "C" bool dom_navigate_submit_target(const char* target_name, const char* url) {
    DomDocument* doc = _js_current_document ? _js_current_document : _js_main_document;
    if (!doc || !url || !url[0]) return false;

    Url* resolved = doc->url ? url_parse_with_base(url, doc->url) : url_parse(url);
    if (!resolved || !url_is_valid(resolved)) {
        if (resolved) url_destroy(resolved);
        resolved = dom_make_fallback_url(url);
        if (!resolved) return false;
    }

    if (!target_name || !target_name[0] || str_ieq_cstr(target_name, "_self")) {
        if (dom_document_replace_url(doc, resolved)) return true;
        url_destroy(resolved);
        return false;
    }

    if (!doc->root) {
        url_destroy(resolved);
        return false;
    }

    DomElement* iframe = dom_find_iframe_by_name((DomNode*)doc->root, target_name);
    if (!iframe) {
        url_destroy(resolved);
        return false;
    }

    Item frame_doc_item = dom_iframe_get_content_document(iframe);
    DomDocument* frame_doc = (DomDocument*)dom_get_foreign_doc(frame_doc_item);
    if (!frame_doc) {
        url_destroy(resolved);
        return false;
    }

    if (!dom_document_replace_url(frame_doc, resolved)) {
        url_destroy(resolved);
        return false;
    }
    _schedule_iframe_load(iframe);
    return true;
}

// ----------------------------------------------------------------------------
// Phase 8C: `new Image(width?, height?)` constructor.
// Creates an HTMLImageElement (`<img>`) parented to the current document, sets
// its `width`/`height` attributes from the (optional) constructor args, and
// returns the wrapped element. The element is NOT inserted into the DOM tree;
// the caller (script) does that explicitly via appendChild/insertBefore.
// ----------------------------------------------------------------------------
static Item dom_image_dimension_attribute(Item dimension, char* buffer,
                                         size_t buffer_size) {
    // Web IDL converts Image's supplied dimensions as unsigned long values.
    JS_ASSIGN_OR_RETURN(number, js_to_number(dimension));
    uint32_t value = (uint32_t)js_to_int32(it2d(number));
    int written = snprintf(buffer, buffer_size, "%u", (unsigned int)value);
    if (written < 0 || (size_t)written >= buffer_size) {
        return js_throw_type_error("Image dimension conversion failed");
    }
    return ItemNull;
}

extern "C" Item js_image_construct(Item width_arg, Item height_arg, int argc) {
    RootFrame roots(2);
    Rooted<Item> width_root(roots, width_arg);
    Rooted<Item> height_root(roots, height_arg);
    char width_attribute[16];
    char height_attribute[16];
    if (argc >= 1) {
        // ToNumber can execute user code, so root constructor arguments first.
        JS_RETURN_IF_ERROR(dom_image_dimension_attribute(width_root.get(),
                                                           width_attribute,
                                                           sizeof(width_attribute)));
    }
    if (argc >= 2) {
        JS_RETURN_IF_ERROR(dom_image_dimension_attribute(height_root.get(),
                                                           height_attribute,
                                                           sizeof(height_attribute)));
    }

    DomDocument* doc = _js_current_document;
    if (!doc) return ItemNull;
    MarkBuilder builder(doc->input);
    Item elem_item = builder.element("img").final();
    Element* elem = elem_item.element;
    DomElement* dom_elem = dom_element_create(doc, "img", elem);
    if (!dom_elem) return ItemNull;
    if (argc >= 1) {
        dom_elem->set_attribute("width", width_attribute);
    }
    if (argc >= 2) {
        dom_elem->set_attribute("height", height_attribute);
    }
    return dom_wrap_element(dom_elem);
}

extern "C" Item dom_image_constructor_body(Item callee, Item this_value,
        Item* args, int argc, uint64_t* result_home) {
    (void)callee;
    (void)this_value;
    (void)result_home;
    Item width_arg = argc >= 1 && args ? args[0] : make_js_undefined();
    Item height_arg = argc >= 2 && args ? args[1] : make_js_undefined();
    return js_image_construct(width_arg, height_arg, argc);
}

// Public: create an empty foreign XML/generic document. qualified_name may be
// null (no document element) or a tag to use as the root.
static Item dom_create_foreign_xml_doc(const char* qualified_name, const char* namespace_uri) {
    Input* input = _js_current_document ? _js_current_document->input : nullptr;
    if (!input) return ItemNull;
    DomDocument* fd = dom_document_create(input);
    if (!fd) return ItemNull;
    // This document borrows its creator's Input and must not release it.
    dom_document_borrow_input_resources(fd);
    // createDocument() starts empty; only HTML documents synthesize a doctype.
    fd->js.implicit_doctype = false;
    fd->xml_document = true;
    if (qualified_name && *qualified_name) {
        // share createElementNS identity so the root retains its namespace and prefix.
        DomElement* root = (DomElement*)dom_create_backed_element_ns_bridge(fd,
            qualified_name, namespace_uri);
        fd->root = lam::up(root);
    }
    return wrap_foreign_doc(fd);
}

extern "C" Item js_create_foreign_xml_doc(const char* qualified_name) {
    return dom_create_foreign_xml_doc(qualified_name, nullptr);
}

// Public: create a DocumentType node. Doctype shares the DomComment storage
// shape, but carries DOM_NODE_DOCTYPE so Range/Selection validation can reject
// it by node type instead of tag-name heuristics.
extern "C" Item dom_create_doctype_node(const char* name,
                                        const char* public_id,
                                        const char* system_id) {
    DomDocument* doc = _js_current_document;
    if (!doc) return ItemNull;
    MarkBuilder builder(doc->input);
    Item item = builder.element("!DOCTYPE").text(name ? name : "")
        .attr("publicId", public_id ? public_id : "")
        .attr("systemId", system_id ? system_id : "").final();
    Element* e = item.element;
    DomComment* dt = dom_comment_create_detached(e, doc);
    if (!dt) return ItemNull;
    return dom_wrap_element(dt);
}

// Save the current document and switch to the supplied foreign doc.
// Returns the previous document pointer (caller must restore via
// dom_restore_active_document).
extern "C" void* dom_swap_active_document(void* new_doc) {
    void* prev = (void*)_js_current_document;
    if (new_doc) {
        _js_current_document = (DomDocument*)new_doc;
    }
    return prev;
}

extern "C" void dom_restore_active_document(void* prev_doc) {
    _js_current_document = (DomDocument*)prev_doc;
}

// ============================================================================
// document.implementation Singleton
// ============================================================================


static Item dom_impl_create_html_document_method(Item title) {
    const char* title_text = fn_to_cstr(title);
    return js_create_foreign_html_doc(title_text ? title_text : "");
}

static Item dom_impl_create_document_method(Item namespace_uri, Item qualified_name, Item doctype) {
    (void)doctype;
    const char* qualified_text = fn_to_cstr(qualified_name);
    return dom_create_foreign_xml_doc(qualified_text, fn_to_cstr(namespace_uri));
}

static Item dom_impl_create_document_type_method(Item name, Item public_id, Item system_id) {
    const char* name_text = fn_to_cstr(name);
    const char* public_text = fn_to_cstr(public_id);
    const char* system_text = fn_to_cstr(system_id);
    return dom_create_doctype_node(name_text ? name_text : "",
        public_text ? public_text : "", system_text ? system_text : "");
}

static Item dom_impl_has_feature_method(Item feature, Item version) {
    (void)feature;
    (void)version;
    // WHATWG requires hasFeature() to return true; the direct callable owns
    // that invariant without re-selecting it from its property spelling.
    return (Item){.item = ITEM_TRUE};
}

// prototype captures validate the receiver before entering the shared document operations.
template <auto Target, typename... Args>
static Item dom_impl_receiver_method(Args... args) {
    if (!dom_is_implementation(dom_realm_receiver())) {
        return dom_realm_throw_type_error("DOMImplementation method called on incompatible receiver");
    }
    return Target(args...);
}

extern "C" void dom_implementation_install_interface(Item prototype) {
    RootFrame roots(1);
    Rooted<Item> prototype_root(roots, prototype);
    if (!roots.valid()) return;
    dom_realm_install_method(prototype_root.get(), "createHTMLDocument",
        static_cast<DomRealmFn1>(dom_impl_receiver_method<dom_impl_create_html_document_method>));
    dom_realm_install_method(prototype_root.get(), "createDocument",
        static_cast<DomRealmFn3>(dom_impl_receiver_method<dom_impl_create_document_method>));
    dom_realm_install_method(prototype_root.get(), "createDocumentType",
        static_cast<DomRealmFn3>(dom_impl_receiver_method<dom_impl_create_document_type_method>));
    dom_realm_install_method(prototype_root.get(), "hasFeature",
        static_cast<DomRealmFn2>(dom_impl_receiver_method<dom_impl_has_feature_method>));
}

extern "C" Item dom_get_implementation(void) {
    if (!dom_ensure_roots()) return ItemNull;
    if (get_type_id(dom_implementation_item) == LMD_TYPE_MAP &&
        dom_is_implementation(dom_implementation_item)) {
        return dom_implementation_item;
    }
    // Root-range cleanup clears expired realm cache slots to zero; zero must
    // rebuild this context-owned DOMImplementation instead of surfacing null.
    // A marker-only Map has no shape storage, so compiled property probes
    // dereference a null data pointer. Use a normal JS object and identify the
    // context-owned singleton by its cache identity instead.
    dom_implementation_item = js_new_object();
    // captured WebIDL prototype methods must share the singleton's callable surface.
    dom_bind_interface_prototype(dom_realm_global(), dom_implementation_item, "DOMImplementation");
    return dom_implementation_item;
}

// ============================================================================
// Computed Style Wrapping
// ============================================================================

typedef const void* (*JsDomStyleHostType)(void);

static bool js_is_style_wrapper(Item item, const void* vmap_marker,
        const void* map_marker, JsDomStyleHostType host_type) {
    TypeId tid = get_type_id(item);
    if (tid == LMD_TYPE_VMAP) {
        return item.vmap &&
            (item.vmap->host_type == vmap_marker ||
             item.vmap->host_type == host_type()) &&
            item.vmap->host_data != nullptr;
    }
    if (tid != LMD_TYPE_MAP) return false;
    Map* m = item.map;
    return m->type == map_marker;
}
JS_FORWARD_STATIC_RETURN(bool, js_is_computed_style, (Item item), js_is_style_wrapper, (item, (const void*)&js_computed_style_vmap_marker, (const void*)&js_computed_style_marker, radiant_dom_computed_style_host_type))
JS_FORWARD_RETURN(bool, dom_is_computed_style_item, (Item item), js_is_computed_style, (item))
JS_FORWARD_STATIC_RETURN(bool, js_is_inline_style, (Item item), js_is_style_wrapper, (item, (const void*)&js_inline_style_vmap_marker, (const void*)&js_inline_style_marker, radiant_dom_inline_style_host_type))
JS_FORWARD_RETURN(bool, dom_is_inline_style_item, (Item item), js_is_inline_style, (item))


static Item dom_get_inline_style_wrapper(DomElement* elem) {
    return dom_cssom_wrap_element_style(elem, elem, false);
}

static Item js_classlist_value_item(DomElement* elem) {
    StrView value = elem ? elem->get_attribute_view("class") : StrView{};
    if (!value.length) return js_name_item("");
    if (memchr(value.str, 0, value.length)) return dom_string_from_view(value);
    StrBuf* sb = strbuf_new_cap(value.length + 1);
    if (!sb) return ItemError;
    for (int i = 0; i < elem->class_count(); i++) {
        strbuf_append_all(sb, 2, i > 0 ? " " : "", elem->class_names()[i]);
    }
    Item result = dom_string_from_view({sb->str, sb->length});
    strbuf_free(sb);
    return result;
}

static Item dom_get_token_list_wrapper(DomElement* elem, Item elem_item,
        DomCollectionVArrayKind kind, const char* cache_key) {
    if (!elem) return ItemNull;
    RootFrame roots(4);
    Rooted<Item> elem_root(roots, elem_item);
    Rooted<Item> expando_root(roots, expando_get_or_create_map((DomNode*)elem));
    // Creating the cache key may collect, so retain the expando before the
    // allocation; otherwise repeated reads can lose their token-list wrapper.
    Rooted<Item> cache_key_root(roots, js_name_item(cache_key));
    Rooted<Item> wrapper_root(roots,
        expando_root.get().item != ITEM_NULL
            ? dom_realm_get(expando_root.get(), cache_key_root.get())
            : ItemNull);
    if (get_type_id(wrapper_root.get()) != LMD_TYPE_VARRAY) {
        wrapper_root.set(dom_token_list_collection_bridge(elem, kind));
        if (expando_root.get().item != ITEM_NULL) {
            dom_realm_set(expando_root.get(), cache_key_root.get(), wrapper_root.get());
        }
    }
    return wrapper_root.get();
}

extern "C" Item dom_get_computed_style(Item elem_item, Item pseudo_item) {
    DomNode* node = (DomNode*)dom_unwrap_element(elem_item);
    if (!node || !node->is_element()) {
        log_debug("dom_get_computed_style: not a DOM element");
        return ItemNull;
    }

    // selector parsing and computed wrappers share the canonical pseudo identities.
    int pseudo_type = 0;
    if (get_type_id(pseudo_item) == LMD_TYPE_STRING || get_type_id(pseudo_item) == LMD_TYPE_SYMBOL) {
        const char* pseudo_str = fn_to_cstr(pseudo_item);
        if (pseudo_str) {
            // handle both "before" and "::before" or ":before"
            while (*pseudo_str == ':') pseudo_str++;
            const CssPseudoElementName* pseudo = css_pseudo_element_lookup(pseudo_str);
            if (pseudo) pseudo_type = pseudo->type;
        }
    }

    DomElement* elem = node->as_element();
    Pool* pool = elem && elem->doc ? elem->doc->document_pool : nullptr;
    DomComputedStyleHost* host = pool ? (DomComputedStyleHost*)pool_calloc(pool, sizeof(DomComputedStyleHost)) : nullptr;
    if (!host) return ItemNull;
    host->elem = elem;
    host->pseudo_type = pseudo_type;

    Item wrapper = dom_cssom_wrap_element_style(elem, host, true);

    log_debug("dom_get_computed_style: created wrapper for <%s> pseudo=%d",
              elem->tag_name() ? elem->tag_name() : "?", pseudo_type);

    return wrapper;
}

// [dom_install_window_computed_style_global moved to lambda/js/js_dom_realm.cpp]

extern "C" Item dom_computed_style_get_property(Item style_item, Item prop_name) {
    if (!js_is_computed_style(style_item)) {
        log_debug("dom_computed_style_get_property: not a computed style object");
        return ItemNull;
    }

    DomElement* elem = nullptr;
    int pseudo_type = 0;
    if (get_type_id(style_item) == LMD_TYPE_VMAP) {
        DomComputedStyleHost* host = (DomComputedStyleHost*)style_item.vmap->host_data;
        elem = host ? (DomElement*)host->elem : nullptr;
        pseudo_type = host ? host->pseudo_type : 0;
    } else {
        Map* wrapper = style_item.map;
        elem = (DomElement*)wrapper->data;
        pseudo_type = (int)wrapper->data_cap;
    }

    if (!elem || !dom_element_is_connected(elem)) return js_name_item("");
    const char* js_prop = fn_to_cstr(prop_name);
    if (!js_prop) return js_name_item("");
    // An immediate CSSOM read resolves the current tree's pending sheet text.
    if (elem->doc && elem->doc->js.inline_stylesheet_mutation_count)
        radiant_sync_mutated_inline_stylesheets(elem->doc);

    // Custom names are literal DOM strings: preserve case, length and punctuation before camel-case conversion.
    bool custom = js_prop[0] == '-' && js_prop[1] == '-' && elem->doc && elem->doc->document_pool;
    CssPropertyCode prop_id = CSS_PROPERTY_UNKNOWN;
    if (!custom) {
        if (get_type_id(prop_name) == LMD_TYPE_STRING &&
            memchr(js_prop, '\0', it2s(prop_name)->len)) return js_name_item("");

        // handle getPropertyValue method separately
        if (strcmp(js_prop, "getPropertyValue") == 0) {
            // return a function-like marker — handled by method dispatch
            return ItemNull;
        }

        char css_prop[128];
        dom_style_camel_to_css_prop(js_prop, css_prop, sizeof(css_prop));
        prop_id = css_property_code_from_name(css_prop);
        if (prop_id == CSS_PROPERTY_UNKNOWN || prop_id == 0) {
            log_debug("dom_computed_style_get_property: unknown CSS property '%s' (from JS '%s')",
                      css_prop, js_prop);
            return js_name_item("");
        }
    }

    // both serializers return transient bytes; custom reads must not retain formatter scratch in the document.
    Pool* pool = mem_pool_create(nullptr, MEM_ROLE_CSS, "cssom.dom.computed_value");
    if (!pool) return js_name_item("");
    String* computed;
    if (custom) {
        size_t name_length = get_type_id(prop_name) == LMD_TYPE_STRING ? it2s(prop_name)->len : strlen(js_prop);
        computed = dom_provider_call(dom_style_engine_ops(), &DomStyleEngineOps::serialize_custom_property,
            pool, elem, js_prop, name_length);
    } else computed = dom_provider_call(dom_style_engine_ops(), &DomStyleEngineOps::serialize_computed_value,
        pool, elem, prop_id, pseudo_type);
    // the JS string copies caller-owned output before the native scratch pool ends.
    Item result = computed ? js_make_string_len(computed->chars, computed->len) : js_name_item("");
    mem_pool_destroy(pool);
    return result;
}

struct DomElementRef {
    const char* property;
    const char* attribute;
    const char* direct_key;
    bool multiple;
};

static const DomElementRef k_command_for = {nullptr, "commandfor", "__command_for_ref", false};

static const DomElementRef k_element_refs[] = {
    {"ariaActiveDescendantElement", "aria-activedescendant", "__aria_active_descendant_ref", false},
    {"ariaControlsElements", "aria-controls", "__aria_controls_refs", true},
    {"ariaDescribedByElements", "aria-describedby", "__aria_described_by_refs", true},
    {"ariaDetailsElements", "aria-details", "__aria_details_refs", true},
    {"ariaErrorMessageElements", "aria-errormessage", "__aria_error_message_refs", true},
    {"ariaFlowToElements", "aria-flowto", "__aria_flow_to_refs", true},
    {"ariaLabelledByElements", "aria-labelledby", "__aria_labelled_by_refs", true},
    {"ariaOwnsElements", "aria-owns", "__aria_owns_refs", true},
    k_command_for,
};

static const DomElementRef* dom_aria_ref_for_property(const char* property) {
    if (!property) return nullptr;
    for (const DomElementRef& row : k_element_refs) {
        if (row.property && strcmp(property, row.property) == 0) return &row;
    }
    return nullptr;
}

static void dom_clear_direct_element_ref(DomElement* elem, const char* attribute) {
    if (!elem || !attribute) return;
    for (const DomElementRef& row : k_element_refs) {
        if (str_icmp_cstr(attribute, row.attribute) != 0) continue;
        RootFrame roots(1);
        Rooted<Item> key(roots, js_name_item(row.direct_key));
        Item previous = ItemNull;
        if (expando_get_property((DomNode*)elem, key.get(), &previous)) {
            expando_set_property((DomNode*)elem, key.get(), ItemNull);
        }
        return;
    }
}

static Item dom_aria_element_ref_get(DomElement* elem, const DomElementRef* row) {
    const char* ids = elem->get_attribute(row->attribute);
    if (!ids && !elem->has_attribute(row->attribute)) return ItemNull;
    if (!ids || !*ids) {
        Item direct = ItemNull;
        if (expando_get_property((DomNode*)elem, js_name_item(row->direct_key), &direct) &&
            get_type_id(direct) != LMD_TYPE_NULL) return direct;
        return row->multiple ? js_array_new(0) : ItemNull;
    }

    // IDREFs resolve within the element's current tree, including detached subtrees.
    DomNode* root = (DomNode*)elem;
    while (root->parent) root = root->parent;
    DomElement* scope = root->is_element() ? root->as_element() : nullptr;
    if (!row->multiple) {
        DomElement* target = dom_find_element_by_id(scope, ids);
        return target ? dom_wrap_element(target) : ItemNull;
    }

    RootFrame roots(2);
    Rooted<Item> found(roots, js_array_new(0));
    Rooted<Item> target_item(roots, ItemNull);
    StrBuf* token = strbuf_new_cap(32);
    for (const char* cursor = ids; *cursor;) {
        while (*cursor && dom_token_list_is_ascii_whitespace(*cursor)) cursor++;
        const char* start = cursor;
        while (*cursor && !dom_token_list_is_ascii_whitespace(*cursor)) cursor++;
        if (cursor == start) break;
        strbuf_reset(token);
        strbuf_append_str_n(token, start, (size_t)(cursor - start));
        DomElement* target = dom_find_element_by_id(scope, token->str);
        if (target) {
            target_item.set(dom_wrap_element(target));
            js_array_push(found.get(), target_item.get());
        }
    }
    strbuf_free(token);
    return found.get();
}

static Item dom_element_ref_set(DomElement* elem, const DomElementRef* row, Item value) {
    RootFrame roots(3);
    Rooted<Item> value_root(roots, value);
    Rooted<Item> key(roots, js_name_item(row->direct_key));
    Rooted<Item> direct(roots, ItemNull);
    TypeId value_type = get_type_id(value_root.get());
    if (value_type == LMD_TYPE_NULL || value_type == LMD_TYPE_UNDEFINED) {
        expando_set_property((DomNode*)elem, key.get(), ItemNull);
        elem->remove_attribute(row->attribute);
    } else if (row->multiple) {
        if (value_type != LMD_TYPE_ARRAY)
            return dom_raise_type_error("ARIA element references require an array of Elements");
        direct.set(js_array_new(0));
        int64_t count = js_array_length(value_root.get());
        for (int64_t i = 0; i < count; i++) {
            Item target = js_elements_get_int(value_root.get(), i);
            DomNode* node = (DomNode*)dom_unwrap_element(target);
            if (!node || !node->is_element())
                return dom_raise_type_error("ARIA element references require Elements");
            js_array_push(direct.get(), target);
        }
        expando_set_property((DomNode*)elem, key.get(), direct.get());
        elem->set_attribute(row->attribute, "");
    } else {
        DomNode* target = (DomNode*)dom_unwrap_element(value_root.get());
        if (!target || target->node_type != DOM_NODE_ELEMENT)
            return dom_raise_type_error("Element reference requires an Element");
        expando_set_property((DomNode*)elem, key.get(), value_root.get());
        elem->set_attribute(row->attribute, "");
    }
    dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem,
                        elem->parent, row->attribute);
    return value_root.get();
}

enum DomButtonCommand {
    DOM_COMMAND_UNKNOWN, DOM_COMMAND_CUSTOM, DOM_COMMAND_TOGGLE_POPOVER,
    DOM_COMMAND_SHOW_POPOVER, DOM_COMMAND_HIDE_POPOVER, DOM_COMMAND_CLOSE,
    DOM_COMMAND_REQUEST_CLOSE, DOM_COMMAND_SHOW_MODAL
};

static const char* const k_button_commands[] = {
    "", "", "toggle-popover", "show-popover", "hide-popover", "close", "request-close", "show-modal"
};

static DomButtonCommand dom_button_command(const char* value) {
    if (!value) return DOM_COMMAND_UNKNOWN;
    if (value[0] == '-' && value[1] == '-') return DOM_COMMAND_CUSTOM;
    for (size_t i = DOM_COMMAND_TOGGLE_POPOVER; i < sizeof(k_button_commands) / sizeof(*k_button_commands); i++) {
        if (str_ieq_cstr(value, k_button_commands[i])) return (DomButtonCommand)i;
    }
    return DOM_COMMAND_UNKNOWN;
}

static DomElement* dom_button_command_target(DomElement* button) {
    const char* id = dom_element_attribute_value_ns(button, "", k_command_for.attribute);
    if (!id) return nullptr;
    DomNode* root = dom_source_tree_root(button);
    if (*id) return dom_find_source_element_by_id(root, id);
    Item stored = ItemNull;
    if (!expando_get_property(button, js_name_item(k_command_for.direct_key), &stored)) return nullptr;
    DomNode* target = (DomNode*)dom_unwrap_element(stored);
    if (!target || target->node_type != DOM_NODE_ELEMENT) return nullptr;
    DomNode* target_root = dom_source_tree_root(target);
    // Direct reflection may reference an element in a containing tree scope.
    for (DomNode* scope = root; scope;) {
        if (scope == target_root) return target->as_element();
        DomElement* element = scope->as_element();
        scope = element ? dom_source_tree_root(element->shadow_host_element()) : nullptr;
    }
    return nullptr;
}

static bool dom_button_can_invoke(DomElement* button) {
    return !dom_find_form_owner(button) || str_ieq_cstr(button->get_attribute("type"), "button");
}

enum DomToggleTaskKind { DOM_DIALOG_TOGGLE, DOM_POPOVER_TOGGLE };

static DomToggleTaskTracker* dom_toggle_tracker(DomElement* element, DomToggleTaskKind kind,
                                               bool ensure) {
    if (kind == DOM_DIALOG_TOGGLE) {
        DomStyleRareExt* state = ensure ? element->ensure_rare_ext() : element->rare_ext.get();
        return state ? &state->dialog_toggle : nullptr;
    }
    PopoverStyle* state = ensure ? element->ensure_popover_style() : element->popover_style();
    return state ? &state->toggle : nullptr;
}

static Item dom_deliver_toggle_task(Item env_item) {
    JS_ENV_UNPACK(env, env_item);
    RootFrame roots(3);
    Rooted<Item> target(roots, env[0]), source(roots, env[1]), event(roots, ItemNull);
    DomNode* node = (DomNode*)dom_unwrap_element(target.get());
    DomElement* elem = node ? node->as_element() : nullptr;
    if (!elem) return make_js_undefined();
    DomToggleTaskTracker* tracker = dom_toggle_tracker(elem, (DomToggleTaskKind)it2i(env[2]), false);
    if (!tracker || !tracker->pending || tracker->generation != (uint32_t)it2i(env[3]))
        return make_js_undefined();

    bool old_open = tracker->old_open;
    bool new_open = it2b(env[4]);
    // A transition from inside a toggle listener starts a new pending task.
    tracker->pending = false;
    event.set(js_create_native_toggle_event("toggle", old_open, new_open, false, source.get()));
    JS_RETURN_IF_ERROR(event.get());
    return dom_dispatch_event(target.get(), event.get());
}

static void dom_queue_toggle_task(DomElement* element, Item target, Item source,
                                  DomToggleTaskKind kind, bool opening) {
    if (!dom_realm_active()) return;
    DomToggleTaskTracker* tracker = dom_toggle_tracker(element, kind, true);
    if (!tracker) return;
    if (!tracker->pending) tracker->old_open = !opening;
    tracker->pending = true;
    // Leave superseded callbacks inert and enqueue the replacement at the
    // tail. Task IDs belong to a realm and cannot be canceled after adoption.
    uint32_t generation = ++tracker->generation;
    Item values[] = {target, source, {.item = i2it(kind)}, {.item = i2it(generation)},
                     {.item = b2it(opening)}};
    js_schedule_native_env(dom_schedule_task, dom_deliver_toggle_task, 0, values, 5);
}

static Item dom_dispatch_before_toggle(Item target, Item source, bool opening) {
    if (!dom_realm_active()) return (Item){.item = ITEM_TRUE};
    RootFrame roots(2);
    Rooted<Item> receiver(roots, target);
    Rooted<Item> event(roots, js_create_native_toggle_event(
        "beforetoggle", !opening, opening, opening, source));
    JS_RETURN_IF_ERROR(event.get());
    return dom_dispatch_event(receiver.get(), event.get());
}

extern "C" void* dom_popover_target_for_button(void* button_ptr) {
    DomElement* button = (DomElement*)button_ptr;
    if (!button || !button->doc || !button->doc->root) return nullptr;
    const char* target_id = button->get_attribute("popovertarget");
    if (!target_id || !*target_id || dom_is_disabled(button)) return nullptr;
    if (dom_element_is_html_tag(button, MARKUP_NAME_INPUT)) {
        FormInputKind kind = form_input_kind(button->get_attribute("type"));
        if (kind != FORM_INPUT_KIND_BUTTON && kind != FORM_INPUT_KIND_IMAGE &&
            kind != FORM_INPUT_KIND_SUBMIT && kind != FORM_INPUT_KIND_RESET) return nullptr;
    } else if (!dom_element_is_html_tag(button, MARKUP_NAME_BUTTON) || !dom_button_can_invoke(button)) {
        return nullptr;
    }
    // Submit and reset use their own activation when associated with a form.
    if ((dom_is_submit_button(button) || radiant_form_is_reset_button(button)) &&
        dom_find_form_owner(button)) return nullptr;
    DomElement* target = dom_find_source_element_by_id(dom_source_tree_root(button), target_id);
    return target && dom_element_attribute_value_ns(target, "", "popover") ? target : nullptr;
}

extern "C" int dom_popover_target_action(void* button_ptr) {
    DomElement* button = (DomElement*)button_ptr;
    const char* action = button ? button->get_attribute("popovertargetaction") : nullptr;
    if (!action || str_icmp_cstr(action, "toggle") == 0) return 0;
    if (str_icmp_cstr(action, "show") == 0) return 1;
    if (str_icmp_cstr(action, "hide") == 0) return 2;
    return 0;
}

static DomPopoverMode dom_popover_mode(const char* value) {
    if (!value) return DOM_POPOVER_NONE;
    if (!*value || str_ieq_cstr(value, "auto")) return DOM_POPOVER_AUTO;
    if (str_ieq_cstr(value, "hint")) return DOM_POPOVER_HINT;
    return DOM_POPOVER_MANUAL;
}

static DomPopoverMode dom_element_popover_mode(DomElement* element) {
    return dom_popover_mode(dom_element_attribute_value_ns(element, "", "popover"));
}

static Item dom_popover_invalid_state(bool throw_exception) {
    return throw_exception ? dom_raise_exception("InvalidStateError", "Popover cannot change visibility")
        : (Item){.item = ITEM_FALSE};
}

static Item dom_check_popover_validity(DomElement* popover, bool expected_open,
                                      DomDocument* expected_document, bool throw_exception,
                                      bool attribute_change = false) {
    if (!popover || (!attribute_change && dom_element_popover_mode(popover) == DOM_POPOVER_NONE)) {
        return throw_exception ? dom_raise_exception("NotSupportedError", "Element has no popover attribute")
            : (Item){.item = ITEM_FALSE};
    }
    if (popover->is_popover_open() != expected_open) return (Item){.item = ITEM_FALSE};
    if (popover->is_dialog_modal() ||
        (expected_document && popover->doc != expected_document) ||
        (!expected_open && (!dom_node_is_connected(popover) ||
            (throw_exception && !dom_doc_has_browsing_context(popover->doc)))))
        return dom_popover_invalid_state(throw_exception);
    return (Item){.item = ITEM_TRUE};
}

struct DomPopoverBoundary {
    uint64_t automatic = 0;
    uint64_t hint = 0;
};

struct DomPopoverStackEntry {
    DomNodeRef ref;
    uint64_t order;
    DomNodeRef previous_focus;
};

struct DomPopoverStacks : DomDocumentResourceData {
    lam::ArrayList<DomPopoverStackEntry> automatic{MEM_CAT_DOM, 0};
    lam::ArrayList<DomPopoverStackEntry> hint{MEM_CAT_DOM, 0};
    uint64_t sequence = 0;
    uint64_t hint_parent = 0;
    uint64_t pointer_down_order = 0;
    int32_t pointer_down_id = 0;
    unsigned hiding = 0;
    bool showing = false;
};

static void dom_destroy_popover_stacks(DomDocumentResourceData* resource) {
    auto* popovers = static_cast<DomPopoverStacks*>(resource);
    popovers->~DomPopoverStacks();
    mem_free(popovers);
}

static DomPopoverStacks* dom_popover_stacks(DomDocument* document, bool create = false) {
    if (!document || document->destroying) return nullptr;
    auto* popovers = (DomPopoverStacks*)document->services.popover_state;
    if (popovers || !create) return popovers;
    // Documents use explicit resource retirement, including the calloc factory path.
    void* storage = mem_alloc(sizeof(DomPopoverStacks), MEM_CAT_DOM);
    if (!storage) return nullptr;
    popovers = new (storage) DomPopoverStacks();
    if (!dom_document_add_resource(document, popovers, dom_destroy_popover_stacks)) {
        dom_destroy_popover_stacks(popovers);
        return nullptr;
    }
    document->services.popover_state = popovers;
    return popovers;
}

static lam::ArrayList<DomPopoverStackEntry>* dom_popover_stack(DomPopoverStacks& popovers,
                                                              DomPopoverMode mode) {
    if (mode == DOM_POPOVER_AUTO) return &popovers.automatic;
    if (mode == DOM_POPOVER_HINT) return &popovers.hint;
    return nullptr;
}

static DomPopoverStackEntry* dom_popover_stack_entry(
        lam::ArrayList<DomPopoverStackEntry>* stack, uint64_t order) {
    if (!stack || !order) return nullptr;
    for (DomPopoverStackEntry& entry : *stack) {
        if (entry.order == order) return &entry;
    }
    return nullptr;
}

static DomElement* dom_document_focused_target(DomDocument* document) {
    DocState* state = document ? document->state : dom_current_state();
    View* view = focus_get(state);
    if (state) return view ? view->as_element() : nullptr;
    // A script mirror cannot restore a cleared native focus area.
    return dom_realm_active() && js_document_active_element &&
        js_document_active_element->doc == document && dom_node_is_connected(js_document_active_element)
        ? js_document_active_element : nullptr;
}

static void dom_restore_popup_focus(DomDocument* document, DomNodeRef previous_focus) {
    if (!document || !previous_focus.address) return;
    DomNode* previous = dom_node_ref_validate(document, previous_focus);
    if (DomElement* candidate = previous ? previous->as_element() : nullptr)
        dom_engine_focus_popup_candidate(document, candidate);
}

static void dom_find_popover_ancestors(DomPopoverBoundary& boundary, DomElement* element,
                                      DomDocument* document) {
    for (DomElement* ancestor = dom_flat_tree_parent(element); ancestor;
         ancestor = dom_flat_tree_parent(ancestor)) {
        if (ancestor->doc != document) continue;
        const PopoverStyle* state = ancestor->popover_style();
        if (!state || !state->open) continue;
        if (state->opened_mode == DOM_POPOVER_AUTO && state->order > boundary.automatic)
            boundary.automatic = state->order;
        if (state->opened_mode == DOM_POPOVER_HINT && state->order > boundary.hint)
            boundary.hint = state->order;
    }
}

static Item dom_hide_popover_stack_until(DomDocument* document,
                                         lam::ArrayList<DomPopoverStackEntry>& stack,
                                         uint64_t endpoint, unsigned flags) {
    // A close listener can hide or remove other entries. Re-read the top
    // after each close. The document guard prevents new entries during hide.
    while (!stack.empty() && stack.back().order > endpoint) {
        DomPopoverStackEntry entry = stack.back();
        DomNode* node = dom_node_ref_validate(document, entry.ref);
        DomElement* element = node ? node->as_element() : nullptr;
        const PopoverStyle* state = element ? element->popover_style() : nullptr;
        if (!state || element->doc != document || !state->open || state->order != entry.order) {
            stack.remove(stack.size() - 1);
            continue;
        }
        Item hidden = dom_hide_popover(element, nullptr, flags | DOM_POPOVER_CLOSE_REMOVED_ATTRIBUTE);
        JS_RETURN_IF_ERROR(hidden);
        if (!stack.empty() && stack.back().order == entry.order) return hidden;
    }
    return (Item){.item = ITEM_TRUE};
}

class DomPopoverHidingScope {
public:
    DomPopoverHidingScope(DomPopoverStacks& popovers, PopoverStyle& state)
        : popovers_(popovers), state_(state), nested_(state.hiding) {
        state_.hiding = true;
        popovers_.hiding++;
    }
    ~DomPopoverHidingScope() {
        state_.hiding = nested_;
        popovers_.hiding--;
    }
    bool nested() const { return nested_; }
private:
    DomPopoverStacks& popovers_;
    PopoverStyle& state_;
    bool nested_;
};

class DomPopoverShowingScope {
public:
    explicit DomPopoverShowingScope(bool& showing) : showing_(showing) { showing_ = true; }
    ~DomPopoverShowingScope() { showing_ = false; }
private:
    bool& showing_;
};

static Item dom_hide_popover(DomElement* element, DomElement* invoker, unsigned flags) {
    // A listener that changes the attribute or detaches the element can
    // finish this close in a nested call.
    PopoverStyle* state = element ? element->popover_style() : nullptr;
    if (state && state->hiding && !state->open)
        return (Item){.item = ITEM_FALSE};
    bool throw_exception = flags & DOM_POPOVER_CLOSE_THROW;
    bool attribute_change = flags & DOM_POPOVER_CLOSE_REMOVED_ATTRIBUTE;
    Item valid = dom_check_popover_validity(element, true, nullptr, throw_exception, attribute_change);
    if (valid.item != ITEM_TRUE) return valid;
    DomDocument* document = element->doc;
    DomPopoverStacks* stacks = dom_popover_stacks(document);
    if (!stacks) return (Item){.item = ITEM_FALSE};
    DomPopoverStacks& popovers = *stacks;
    RootFrame roots(2);
    DomPopoverHidingScope scope(popovers, *state);
    bool fire_events = (flags & DOM_POPOVER_CLOSE_EVENTS) && !scope.nested() && dom_realm_active();
    Rooted<Item> target(roots, fire_events ? dom_wrap_element(element) : ItemNull);
    Rooted<Item> source(roots, fire_events && invoker ? dom_wrap_element(invoker) : ItemNull);

    uint64_t order = state->order;
    auto* stack = dom_popover_stack(popovers, state->opened_mode);
    unsigned descendant_flags = flags & DOM_POPOVER_CLOSE_RESTORE_FOCUS;
    if (fire_events) descendant_flags |= DOM_POPOVER_CLOSE_EVENTS;
    bool initially_focused_inside = dom_shadow_including_contains(
        element, dom_document_focused_target(document));
    if (stack) {
        if (popovers.hint_parent == order)
            JS_RETURN_IF_ERROR(dom_hide_popover_stack_until(document, popovers.hint, 0, descendant_flags));
        JS_RETURN_IF_ERROR(dom_hide_popover_stack_until(document, *stack, order, descendant_flags));
        if (!element->is_popover_open()) return (Item){.item = ITEM_FALSE};
        valid = dom_check_popover_validity(element, true, document, throw_exception, attribute_change);
        if (valid.item != ITEM_TRUE) return valid;
    }
    if (fire_events) {
        JS_RETURN_IF_ERROR(dom_dispatch_before_toggle(target.get(), source.get(), false));
        if (!element->is_popover_open()) return (Item){.item = ITEM_FALSE};
        valid = dom_check_popover_validity(element, true, document, throw_exception, attribute_change);
        if (valid.item != ITEM_TRUE) return valid;
    }
    DomNodeRef focus_return{};
    if (stack && !stack->empty() && stack->back().order == order) {
        if (flags & DOM_POPOVER_CLOSE_RESTORE_FOCUS) {
            DomElement* focused = dom_document_focused_target(document);
            // A dependent close may already have cleared focus inside the parent.
            if (focused ? dom_shadow_including_contains(element, focused) : initially_focused_inside)
                focus_return = stack->back().previous_focus;
        }
        stack->remove(stack->size() - 1);
    }
    if (popovers.hint.empty() || popovers.hint_parent == order) popovers.hint_parent = 0;
    state->attribute_mode = DOM_POPOVER_NONE;
    state->opened_mode = DOM_POPOVER_NONE;
    state->order = 0;
    state->open = false;
    dom_top_layer_remove(element);
    if (fire_events) dom_queue_toggle_task(
        element, target.get(), source.get(), DOM_POPOVER_TOGGLE, false);
    dom_mutation_notify(DOM_JS_MUTATION_STYLE, element, element->parent,
                        nullptr, nullptr, CSS_PROPERTY_UNKNOWN, true);
    dom_restore_popup_focus(document, focus_return);
    return (Item){.item = ITEM_TRUE};
}

static Item dom_show_popover(DomElement* element, DomElement* invoker, bool throw_exception = false) {
    DomDocument* document = element ? element->doc : nullptr;
    DomPopoverStacks* existing = dom_popover_stacks(document);
    if (existing && (existing->showing || existing->hiding))
        return dom_popover_invalid_state(throw_exception);
    Item valid = dom_check_popover_validity(element, false, nullptr, throw_exception);
    if (valid.item != ITEM_TRUE) return valid;
    PopoverStyle* state = element->ensure_popover_style();
    DomPopoverStacks* stacks = dom_popover_stacks(document, true);
    if (!state || !stacks) return ItemError;
    DomPopoverStacks& popovers = *stacks;
    RootFrame roots(2);
    DomPopoverShowingScope scope(popovers.showing);
    Rooted<Item> target(roots, ItemNull), source(roots, ItemNull);
    if (dom_realm_active()) {
        target.set(dom_wrap_element(element));
        if (invoker) source.set(dom_wrap_element(invoker));
        Item allowed = dom_dispatch_before_toggle(target.get(), source.get(), true);
        if (allowed.item != ITEM_TRUE) return allowed;
        valid = dom_check_popover_validity(element, false, document, throw_exception);
        if (valid.item != ITEM_TRUE) return valid;
    }

    DomPopoverMode mode = dom_element_popover_mode(element);
    DomPopoverMode opened_mode = mode;
    DomNodeRef previous_focus{};
    if (mode == DOM_POPOVER_AUTO || mode == DOM_POPOVER_HINT) {
        DomPopoverBoundary boundary;
        dom_find_popover_ancestors(boundary, element, document);
        if (invoker) dom_find_popover_ancestors(boundary, invoker, document);
        // Hint ancestors outrank automatic ancestors. An automatic popover
        // opened under a hint joins that hint's stack.
        if (boundary.hint) opened_mode = DOM_POPOVER_HINT;
        JS_RETURN_IF_ERROR(dom_hide_popover_stack_until(
            document, popovers.hint, boundary.hint, DOM_POPOVER_CLOSE_EVENTS));
        if (opened_mode == DOM_POPOVER_AUTO) {
            JS_RETURN_IF_ERROR(dom_hide_popover_stack_until(
                document, popovers.automatic, boundary.automatic, DOM_POPOVER_CLOSE_EVENTS));
        }
        // A different popover's closing listener may have changed this one.
        if (mode != dom_element_popover_mode(element)) return dom_popover_invalid_state(throw_exception);
        valid = dom_check_popover_validity(element, false, document, throw_exception);
        if (valid.item != ITEM_TRUE) return valid;
        if (popovers.automatic.empty() && popovers.hint.empty())
            previous_focus = dom_node_ref(dom_document_focused_target(document));
        auto* stack = dom_popover_stack(popovers, opened_mode);
        uint64_t order = ++popovers.sequence;
        if (!stack->push_back({dom_node_ref(element), order, {}})) return ItemError;
        if (!dom_top_layer_add(element, invoker)) {
            stack->remove(stack->size() - 1);
            return ItemError;
        }
        state->order = order;
        if (opened_mode == DOM_POPOVER_HINT && !boundary.hint &&
            dom_popover_stack_entry(&popovers.automatic, boundary.automatic))
            popovers.hint_parent = boundary.automatic;
    } else if (!dom_top_layer_add(element, invoker)) return ItemError;
    state->attribute_mode = mode;
    state->opened_mode = opened_mode;
    state->open = true;
    dom_notify_mutation(DOM_JS_MUTATION_STYLE, element, element->parent);
    // Focus handlers may remove the popover. The opening event task still
    // belongs to the element that entered the showing state.
    dom_focus_open_popup(element);
    if (previous_focus.address && element->doc == document && element->is_popover_open()) {
        auto* entry = dom_popover_stack_entry(
            dom_popover_stack(popovers, opened_mode), state->order);
        if (entry) entry->previous_focus = previous_focus;
    }
    dom_queue_toggle_task(element, target.get(), source.get(), DOM_POPOVER_TOGGLE, true);
    return (Item){.item = ITEM_TRUE};
}

static void dom_popover_attribute_changed(DomElement* element) {
    const PopoverStyle* state = element ? element->popover_style() : nullptr;
    if (!state || !state->open) return;
    if (state->attribute_mode != dom_element_popover_mode(element)) {
        // The reflected attribute can already be absent. Close by the mode
        // in which the popover opened and preserve the listener's final write.
        dom_hide_popover(element, nullptr, DOM_POPOVER_CLOSE_EVENTS |
            DOM_POPOVER_CLOSE_RESTORE_FOCUS | DOM_POPOVER_CLOSE_REMOVED_ATTRIBUTE);
    }
}

extern "C" bool dom_activate_popover(void* popover_ptr, int action, void* source_ptr) {
    DomElement* popover = (DomElement*)popover_ptr;
    DomElement* source = (DomElement*)source_ptr;
    bool opening = action == 1 || (action == 0 && popover && !popover->is_popover_open());
    Item result = opening ? dom_show_popover(popover, source) :
        dom_hide_popover(popover, source, DOM_POPOVER_CLOSE_EVENTS | DOM_POPOVER_CLOSE_RESTORE_FOCUS);
    return result.item == ITEM_TRUE;
}

static void dom_hide_popovers_until(DomDocument* document, DomPopoverBoundary boundary) {
    DomPopoverStacks* popovers = dom_popover_stacks(document);
    if (!popovers) return;
    uint64_t automatic = boundary.hint ? popovers->hint_parent : boundary.automatic;
    dom_hide_popover_stack_until(document, popovers->hint, boundary.hint, DOM_POPOVER_CLOSE_EVENTS);
    dom_hide_popover_stack_until(document, popovers->automatic, automatic, DOM_POPOVER_CLOSE_EVENTS);
}

static void dom_hide_popovers_for_dialog(DomElement* dialog) {
    DomDocument* document = dialog->doc;
    if (!document) return;
    DomPopoverBoundary boundary;
    dom_find_popover_ancestors(boundary, dialog, document);
    dom_hide_popovers_until(document, boundary);
}

struct DomPopoverRebuild {
    DomPopoverStacks& popovers;
    DomNode* old_root;
    DomNode* new_root;
    DomPopoverRebuildMatch match;
};

static void dom_rebind_open_popover(DomElement* element, void* userdata) {
    PopoverStyle* previous = element->popover_style();
    if (!previous || !previous->open) return;
    auto* rebuild = (DomPopoverRebuild*)userdata;
    DomNode* match = (DomNode*)rebuild->match(element, rebuild->old_root, rebuild->new_root);
    DomElement* candidate = match ? match->as_element() : nullptr;
    if (candidate == element) return;
    PopoverStyle* next = candidate && dom_element_popover_mode(candidate) == previous->attribute_mode
        ? candidate->ensure_popover_style() : nullptr;
    if (!next) {
        dom_hide_popover(element, nullptr, DOM_POPOVER_CLOSE_REMOVED_ATTRIBUTE);
        return;
    }
    // The replacement keeps its order and effective mode. Detaching the old
    // wrapper cannot leave a second entry or change the stack boundary.
    next->open = true;
    next->order = previous->order;
    next->opened_mode = previous->opened_mode;
    next->attribute_mode = previous->attribute_mode;
    auto* entry = dom_popover_stack_entry(
        dom_popover_stack(rebuild->popovers, next->opened_mode), next->order);
    if (entry) entry->ref = dom_node_ref(candidate);
    dom_top_layer_rebind(element, candidate);
    previous->open = false;
    previous->order = 0;
    previous->opened_mode = DOM_POPOVER_NONE;
    previous->attribute_mode = DOM_POPOVER_NONE;
}

extern "C" void dom_popover_follow_rebuild(void* doc, void* old_root, void* new_root,
                                            DomPopoverRebuildMatch match) {
    auto* stacks = dom_popover_stacks((DomDocument*)doc);
    if (!stacks || !old_root || old_root == new_root || !match) return;
    DomPopoverRebuild rebuild{*stacks, (DomNode*)old_root, (DomNode*)new_root, match};
    dom_walk_shadow_including_elements(rebuild.old_root, dom_rebind_open_popover, &rebuild);
}

static const PopoverStyle* dom_clicked_popover(DomElement* target) {
    const PopoverStyle* inside = nullptr;
    const PopoverStyle* invoked = nullptr;
    for (DomElement* current = target; current && !(inside && invoked);
         current = dom_flat_tree_parent(current)) {
        const PopoverStyle* state = current->popover_style();
        if (!inside && state && state->open && state->order) inside = state;
        if (invoked) continue;
        DomElement* candidate = (DomElement*)dom_popover_target_for_button(current);
        if (dom_element_is_html_tag(current, MARKUP_NAME_BUTTON) && !dom_is_disabled(current) &&
                dom_button_can_invoke(current)) {
            if (DomElement* command_target = dom_button_command_target(current)) {
                DomButtonCommand command = dom_button_command(current->get_attribute("command"));
                candidate = command >= DOM_COMMAND_TOGGLE_POPOVER && command <= DOM_COMMAND_HIDE_POPOVER
                    ? command_target : nullptr;
            }
        }
        const PopoverStyle* candidate_state = candidate ? candidate->popover_style() : nullptr;
        if (candidate_state && candidate_state->open && candidate_state->order) invoked = candidate_state;
    }
    if (!inside || !invoked) return inside ? inside : invoked;
    if (inside->opened_mode != invoked->opened_mode)
        return inside->opened_mode == DOM_POPOVER_HINT ? inside : invoked;
    return inside->order > invoked->order ? inside : invoked;
}

extern "C" void dom_popover_pointer_event(void* doc_ptr, void* target_ptr,
                                           const char* type, int32_t pointer_id) {
    DomDocument* document = (DomDocument*)doc_ptr;
    if (!document || !pointer_id || !type) return;
    DomPopoverStacks* stacks = dom_popover_stacks(document);
    if (!stacks) return;
    DomPopoverStacks& popovers = *stacks;
    if (popovers.automatic.empty() && popovers.hint.empty()) {
        popovers.pointer_down_id = 0;
        return;
    }
    bool down = strcmp(type, "pointerdown") == 0;
    if (!down) {
        if (popovers.pointer_down_id != pointer_id) return;
        if (strcmp(type, "pointercancel") == 0) {
            popovers.pointer_down_id = 0;
            return;
        }
        if (strcmp(type, "pointerup") != 0) return;
        popovers.pointer_down_id = 0;
    }
    const PopoverStyle* clicked = dom_clicked_popover((DomElement*)target_ptr);
    uint64_t order = clicked ? clicked->order : 0;
    if (down) {
        popovers.pointer_down_id = pointer_id;
        popovers.pointer_down_order = order;
        return;
    }
    // A drag across popup boundaries is distinct from a click on either side.
    if (order != popovers.pointer_down_order) return;
    DomPopoverBoundary boundary;
    if (clicked && clicked->opened_mode == DOM_POPOVER_HINT) boundary.hint = order;
    else boundary.automatic = order;
    dom_hide_popovers_until(document, boundary);
}

static const char* dom_normalize_contenteditable(const char* value) {
    if (!value || *value == '\0' || str_icmp_cstr(value, "true") == 0) return "true";
    if (str_icmp_cstr(value, "false") == 0) return "false";
    if (str_icmp_cstr(value, "plaintext-only") == 0) return "plaintext-only";
    if (str_icmp_cstr(value, "inherit") == 0) return "inherit";
    return nullptr;
}

static const char* dom_autocapitalize_state(const char* value, bool missing_is_empty) {
    if (!value) return missing_is_empty ? "" : "sentences";
    if (*value == '\0') return "";
    if (str_icmp_cstr(value, "off") == 0 || str_icmp_cstr(value, "none") == 0) return "none";
    if (str_icmp_cstr(value, "on") == 0 || str_icmp_cstr(value, "sentences") == 0) return "sentences";
    if (str_icmp_cstr(value, "characters") == 0) return "characters";
    if (str_icmp_cstr(value, "words") == 0) return "words";
    return "sentences";
}
JS_FORWARD_STATIC_RETURN(bool, dom_autocapitalize_inherits_from_form, (DomElement* elem), _is_tag, (elem, "button") || _is_tag(elem, "fieldset") || _is_tag(elem, "input") || _is_tag(elem, "output") || _is_tag(elem, "select") || _is_tag(elem, "textarea"))

static DomElement* dom_form_owner(DomElement* elem) {
    if (!elem) return nullptr;
    const char* form_id = elem->get_attribute("form");
    if (form_id && *form_id) {
        DomDocument* doc = elem->doc ? elem->doc : _js_current_document;
        DomElement* root = doc ? doc->root : nullptr;
        return dom_find_element_by_id(root, form_id);
    }
    DomNode* p = elem->parent;
    while (p) {
        if (p->is_element()) {
            DomElement* pe = p->as_element();
            if (_is_tag(pe, "form")) return pe;
        }
        p = p->parent;
    }
    return nullptr;
}

static const char* dom_get_autocapitalize(DomElement* elem) {
    if (!elem) return "";
    const char* own = elem->get_attribute("autocapitalize");
    if (own) return dom_autocapitalize_state(own, true);
    if (dom_autocapitalize_inherits_from_form(elem)) {
        DomElement* form = dom_form_owner(elem);
        if (form) {
            const char* form_value = form->get_attribute("autocapitalize");
            if (form_value && *form_value) return dom_autocapitalize_state(form_value, false);
        }
    }
    return "";
}
JS_FORWARD_STATIC_EXPRESSION(bool, dom_autocorrect_attr_state, (const char* value), (!(value && str_icmp_cstr(value, "off") == 0)))

static bool dom_autocorrect_disabled_by_input_type(DomElement* elem) {
    if (!_is_tag(elem, "input")) return false;
    const char* type = elem->get_attribute("type");
    if (!type) return false;
    return str_icmp_cstr(type, "password") == 0 ||
        str_icmp_cstr(type, "email") == 0 ||
        str_icmp_cstr(type, "url") == 0;
}

static bool dom_get_autocorrect(DomElement* elem) {
    if (!elem) return true;
    if (dom_autocorrect_disabled_by_input_type(elem)) return false;
    const char* own = elem->get_attribute("autocorrect");
    if (own || elem->has_attribute("autocorrect"))
        return dom_autocorrect_attr_state(own ? own : "");
    if (dom_autocapitalize_inherits_from_form(elem)) {
        DomElement* form = dom_form_owner(elem);
        if (form) {
            const char* form_value = form->get_attribute("autocorrect");
            if (form_value || form->has_attribute("autocorrect"))
                return dom_autocorrect_attr_state(form_value ? form_value : "");
        }
    }
    return true;
}

static bool dom_spellcheck_state_from_value(const char* value, bool* out) {
    if (!value || *value == '\0' || str_icmp_cstr(value, "true") == 0) {
        *out = true;
        return true;
    }
    if (str_icmp_cstr(value, "false") == 0) {
        *out = false;
        return true;
    }
    return false;
}

static bool dom_get_spellcheck(DomElement* elem) {
    DomNode* p = (DomNode*)elem;
    while (p) {
        if (p->is_element()) {
            DomElement* e = p->as_element();
            const char* value = e->get_attribute("spellcheck");
            bool state = true;
            if (value && dom_spellcheck_state_from_value(value, &state)) return state;
        }
        p = p->parent;
    }
    return true;
}

static const char* dom_writing_suggestions_attr_state(const char* value) {
    if (!value || *value == '\0' || str_icmp_cstr(value, "true") == 0) return "true";
    if (str_icmp_cstr(value, "false") == 0) return "false";
    return "true";
}

static const char* dom_get_writing_suggestions(DomElement* elem) {
    DomNode* p = (DomNode*)elem;
    while (p) {
        if (p->is_element()) {
            DomElement* e = p->as_element();
            if (e->has_attribute("writingsuggestions")) {
                return dom_writing_suggestions_attr_state(
                    e->get_attribute("writingsuggestions"));
            }
        }
        p = p->parent;
    }
    return "true";
}

static bool dom_data_attr_to_dataset_key(const char* attr, char* out, size_t out_cap) {
    if (!attr || !out || out_cap == 0 || strncmp(attr, "data-", 5) != 0) return false;
    const char* p = attr + 5;
    if (!*p) return false;
    size_t len = 0;
    bool upper_next = false;
    while (*p) {
        char c = *p++;
        if (c == '-') {
            upper_next = true;
            continue;
        }
        if (len + 1 >= out_cap) return false;
        if (upper_next && c >= 'a' && c <= 'z') c = (char)(c - 32);
        out[len++] = c;
        upper_next = false;
    }
    out[len] = '\0';
    return len > 0;
}

extern "C" Item dom_dataset_property(Item elem_item) {
    DomElement* elem = (DomElement*)dom_unwrap_element(elem_item);
    if (!elem) return ItemNull;
    JS_ROOTS(roots,
        elem_root, elem_item,
        dataset_root, js_new_object(),
        key_root, js_string_key("__lambda_dataset_element"),
        value_root, elem_item);
    // Dataset construction allocates keys and shapes; root the unfinished view
    // and owner so a collection cannot leave an asynchronously retained wrapper stale.
    js_define_own_key_storage(dataset_root.get(), key_root.get(), elem_root.get());
    // keep the dataset owner marker private; copying it makes ordinary objects
    // route later writes back to the source element instead of storing fields.
    js_mark_non_enumerable(dataset_root.get(), key_root.get());
    int attr_count = 0;
    const char** names = elem->attribute_names(&attr_count);
    for (int i = 0; i < attr_count; i++) {
        char key_buf[128];
        if (!dom_data_attr_to_dataset_key(names[i], key_buf, sizeof(key_buf))) continue;
        StrView value = elem->get_attribute_view(names[i]);
        key_root.set(js_name_item(key_buf));
        if (!value.str) value.str = "";
        value_root.set(dom_string_from_view(value));
        js_define_own_key_storage(dataset_root.get(), key_root.get(), value_root.get());
    }
    return dataset_root.get();
}

static bool dom_has_valid_int_attr(DomElement* elem, const char* attr, long* out) {
    if (!elem || !attr) return false;
    const char* value = elem->get_attribute(attr);
    if (!value) return false;
    char* end = nullptr;
    long parsed = strtol(value, &end, 10);
    if (end == value) return false;
    while (end && *end) {
        if (!isspace((unsigned char)*end)) return false;
        end++;
    }
    if (out) *out = parsed;
    return true;
}

static bool dom_is_first_summary_child(DomElement* elem) {
    if (!dom_element_is_html_tag(elem, MARKUP_NAME_SUMMARY)) return false;
    DomNode* parent = dom_source_parent(elem);
    DomElement* details = parent ? parent->as_element() : nullptr;
    return dom_element_is_html_tag(details, MARKUP_NAME_DETAILS) && dom_details_first_summary(details) == elem;
}

static bool dom_is_disabled_for_focus(DomElement* elem) {
    if (!elem) return true;
    return dom_engine_control_is_disabled(elem->doc ? elem->doc->state : dom_current_state(),
                                    static_cast<View*>(elem));
}

static bool dom_is_editing_host(DomElement* elem) {
    if (!elem || !elem->has_attribute("contenteditable")) return false;
    const char* state = dom_normalize_contenteditable(
        elem->get_attribute("contenteditable"));
    return state && (strcmp(state, "true") == 0 || strcmp(state, "plaintext-only") == 0);
}

static int dom_default_tab_index(DomElement* elem) {
    if (!elem || !elem->tag_name()) return -1;
    if (_is_tag(elem, "input") || _is_tag(elem, "button") ||
        _is_tag(elem, "select") || _is_tag(elem, "textarea") ||
        _is_tag(elem, "iframe") || _is_tag(elem, "object")) {
        return 0;
    }
    if (_is_tag(elem, "a")) return 0;
    if (dom_is_first_summary_child(elem)) return 0;
    return -1;
}

static bool dom_is_script_focusable(DomElement* elem) {
    if (!elem || !dom_node_is_connected((DomNode*)elem) || dom_node_is_inert(elem)) return false;
    if (dom_engine_content_hidden_for_user_agent(elem)) return false;
    // the rendering provider accounts for CSS overrides of the hidden attribute.
    const DomStyleEngineOps* style = dom_style_engine_ops();
    if (style) {
        if (dom_provider_call(style, &DomStyleEngineOps::focus_is_hidden, elem)) return false;
    } else if (elem->has_attribute("hidden")) return false;
    if (dom_is_disabled_for_focus(elem)) return false;

    long tabindex = 0;
    if (dom_has_valid_int_attr(elem, "tabindex", &tabindex)) return true;
    if (_is_tag(elem, "input")) {
        const char* type = elem->get_attribute("type");
        return !type || str_icmp_cstr(type, "hidden") != 0;
    }
    if (_is_tag(elem, "button") || _is_tag(elem, "select") ||
        _is_tag(elem, "textarea") || _is_tag(elem, "iframe") ||
        _is_tag(elem, "area")) {
        return true;
    }
    if (dom_element_is_html_tag(elem, MARKUP_NAME_DIALOG))
        return elem->has_attribute("open") || elem->is_popover_open();
    if (_is_tag(elem, "a")) return elem->has_attribute("href");
    if (dom_is_first_summary_child(elem)) return true;
    if (dom_is_editing_host(elem)) return true;
    return false;
}

static void dom_focus_open_popup(DomElement* element) {
    if (!dom_node_is_connected(element)) return;
    bool dialog = dom_element_is_html_tag(element, MARKUP_NAME_DIALOG);
    DomElement* candidate = nullptr;
    DomElement* first_control = nullptr;
    if (element->has_attribute("autofocus")) {
        candidate = element;
    } else {
        for (DomNode* node = dom_source_next_in_tree(element, element); node;
             node = dom_source_next_in_tree(element, node)) {
            DomElement* descendant = node->as_element();
            if (descendant && descendant->has_attribute("autofocus") &&
                dom_is_script_focusable(descendant)) {
                candidate = descendant;
                break;
            }
            if (dialog && !first_control && descendant && radiant_event_host_focusable(descendant, false))
                first_control = descendant;
        }
    }
    if (!candidate && dialog) candidate = first_control ? first_control : element;
    if (!candidate) return;
    // The view used by the focus transition must reflect the newly open popover.
    dom_ensure_geometry_snapshot(candidate->doc);
    dom_engine_focus_popup_candidate(candidate->doc, candidate);
}

static void dom_dispatch_focus_events(DomElement* elem) {
    if (!elem) return;
    RootFrame roots(2);
    Rooted<Item> element(roots, dom_wrap_element(elem));
    Rooted<Item> event(roots, js_create_native_focus_event("focus", ItemNull));
    dom_dispatch_event(element.get(), event.get());
    event.set(js_create_native_focus_event("focusin", ItemNull));
    dom_dispatch_event(element.get(), event.get());
}

static bool dom_flat_subtree_contains_focus(DomElement* changed_elem, DomElement* focused) {
    for (DomElement* current = focused; current; current = dom_flat_tree_parent(current)) {
        if (current == changed_elem) return true;
    }
    return false;
}

static void dom_recheck_focus_in(DomElement* changed_elem) {
    if (!changed_elem) return;
    DocState* state = changed_elem->doc ? changed_elem->doc->state : dom_current_state();
    if (state) {
        View* focused = focus_get(state);
        DomElement* element = focused ? focused->as_element() : nullptr;
        if (dom_flat_subtree_contains_focus(changed_elem, element) && !dom_is_script_focusable(element)) {
            focus_clear(state);
        }
    }
    if (js_active_runtime_state && js_document_active_element &&
        dom_flat_subtree_contains_focus(changed_elem, js_document_active_element) &&
        !dom_is_script_focusable(js_document_active_element)) {
        js_document_active_element = nullptr;
    }
}

static bool dom_style_preserves_leading_ws(DomElement* elem, bool inherited) {
    const char* style = elem ? elem->get_attribute("style") : nullptr;
    if (!style) return inherited;
    const char* ws = strstr(style, "white-space");
    if (!ws) return inherited;
    return strstr(ws, "pre") != nullptr || strstr(ws, "break-spaces") != nullptr;
}

static bool dom_text_initial_offset(DomText* text, bool preserve_ws, uint32_t* out_offset) {
    if (!text || !text->text || text->length == 0) return false;
    if (preserve_ws) {
        *out_offset = 0;
        return true;
    }

    const char* chars = text->text;
    size_t len = text->length;
    size_t first_visible = str_span(chars, len, str_is_html_space);
    if (first_visible == len) return false;
    *out_offset = (uint32_t)utf8_to_utf16_length(chars, first_visible);
    return true;
}

static bool dom_find_initial_editing_boundary(DomElement* elem,
                                                 bool preserve_ws,
                                                 DomBoundary* out_boundary) {
    if (!elem || !out_boundary) return false;
    bool child_preserve_ws = dom_style_preserves_leading_ws(elem, preserve_ws);
    uint32_t index = 0;
    bool have_empty_prefix = false;
    uint32_t empty_prefix_index = 0;
    for (DomNode* child = elem->first_child; child; child = child->next_sibling, index++) {
        if (dom_is_generated_pseudo_node(child)) {
            // Generated ::before/::after trees are layout artifacts; a DOM
            // editing host must place its selection in authored content.
            continue;
        }
        if (child->is_text()) {
            uint32_t offset = 0;
            if (dom_text_initial_offset(child->as_text(), child_preserve_ws, &offset)) {
                out_boundary->node = child;
                out_boundary->offset = offset;
                return true;
            }
            if (!have_empty_prefix) {
                have_empty_prefix = true;
                empty_prefix_index = index;
            }
            continue;
        }
        if (!child->is_element()) continue;

        DomElement* child_elem = child->as_element();
        if (child_elem->has_attribute("contenteditable")) {
            const char* ce = dom_normalize_contenteditable(
                child_elem->get_attribute("contenteditable"));
            if (ce && strcmp(ce, "false") == 0) {
                out_boundary->node = (DomNode*)elem;
                out_boundary->offset = have_empty_prefix ? empty_prefix_index : index;
                return true;
            }
        }
        if (_is_tag(child_elem, "br") || _is_tag(child_elem, "input") ||
            _is_tag(child_elem, "textarea") || _is_tag(child_elem, "hr")) {
            out_boundary->node = (DomNode*)elem;
            out_boundary->offset = index;
            return true;
        }
        if (dom_find_initial_editing_boundary(child_elem, child_preserve_ws, out_boundary)) {
            return true;
        }
        if (!have_empty_prefix) {
            have_empty_prefix = true;
            empty_prefix_index = index;
        }
    }
    return false;
}

static bool dom_selection_is_inside_element(DomSelection* selection,
                                               DomElement* elem) {
    if (!selection || !elem || selection->range_count == 0 ||
        !selection->ranges[0]) {
        return false;
    }
    DomRange* range = selection->ranges[0];
    DomNode* root = (DomNode*)elem;
    return range->start.node && range->end.node &&
        dom_node_contains(root, range->start.node) &&
        dom_node_contains(root, range->end.node);
}

static void dom_focus_set_selection_for_element(DocState* state, DomElement* elem) {
    if (!state || !elem) return;
    const char* exc = nullptr;
    if (tc_is_text_control_elem(elem) && elem->parent) {
        tc_ensure_init(elem);
        FormControlProp* form = elem->form_storage();
        tc_set_active_element(state, elem);
        tc_set_last_focused_text_control(state, elem);
        if (form) {
            state_store_set_text_control_selection(state, elem,
                form->selection_start, form->selection_end,
                form->selection_direction);
        }
        return;
    }

    if (dom_is_editing_host(elem)) {
        DomSelection* existing = state->dom_selection;
        bool selection_inside = dom_selection_is_inside_element(existing, elem);
        if (selection_inside) {
            return;
        }
        DomBoundary boundary = { (DomNode*)elem, 0 };
        dom_find_initial_editing_boundary(elem, false, &boundary);
        if (!state_store_set_selection(state, &boundary, &boundary, &exc)) {
            log_debug("dom_focus_selection_editing_host_failed: %s",
                      exc ? exc : "unknown");
        }
    }
}

extern "C" void dom_focus_if_editing_host_for_selection(void* dom_node) {
    DomNode* node = (DomNode*)dom_node;
    DomElement* elem = nullptr;
    while (node) {
        if (node->is_element()) {
            DomElement* candidate = node->as_element();
            if (dom_is_editing_host(candidate)) {
                elem = candidate;
                break;
            }
        }
        node = node->parent;
    }
    if (!elem) return;
    if (!dom_is_script_focusable(elem)) return;
    DocState* state = elem->doc ? elem->doc->state : dom_current_state();
    View* old_focus = state ? focus_get(state) : nullptr;
    js_document_active_element = elem;
    dom_engine_control_focus_programmatic(state, (View*)elem, false);
    if (old_focus != (View*)elem) dom_dispatch_focus_events(elem);
}

static Item dom_throw_syntax_error(const char* message) {
    Item name = js_name_item("SyntaxError");
    Item msg = js_name_item(message ? message : "SyntaxError");
    return dom_raise(name, msg);
}
JS_FORWARD_ITEM(dom_throw_contenteditable_syntax_error, (void), dom_throw_syntax_error, ("Invalid contentEditable value"))

// ============================================================================
// Helper: CSS selector parse + match
// ============================================================================

// Helper: recursive textContent extraction
// ============================================================================

static Item dom_text_content_item(DomElement* elem) {
    StrBuf* sb = strbuf_new_cap(32);
    dom_collect_text_content((DomNode*)elem, sb);
    String* text = heap_create_name(sb->str ? sb->str : "", sb->length);
    strbuf_free(sb);
    return (Item){.item = s2it(text)};
}

static Item dom_text_data_item(const DomText* text) {
    return {.item = s2it(heap_create_name(text->text ? text->text.get() : "", text->length))};
}

static Item dom_attribute_data_item(const DomAttr* attribute) {
    return dom_string_from_view({attribute->value.get(), attribute->value_length});
}

static Item dom_comment_data_item(const DomComment* comment) {
    return dom_string_from_view({comment->content ? comment->content.get() : "", comment->length});
}
JS_FORWARD_STATIC_EXPRESSION(bool, dom_ascii_space, (char ch), (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f'))

static bool dom_style_decl_name_matches(const char* seg, const char* end,
                                           const char* prop_name,
                                           const char** colon_out = nullptr) {
    if (colon_out) *colon_out = nullptr;
    if (!seg || !end || !prop_name || end < seg) return false;
    const char* colon = nullptr;
    for (const char* p = seg; p < end; p++) {
        if (*p == ':') {
            colon = p;
            break;
        }
    }
    if (!colon) return false;
    const char* name_start = seg;
    const char* name_end = colon;
    while (name_start < name_end && dom_ascii_space(*name_start)) name_start++;
    while (name_end > name_start && dom_ascii_space(name_end[-1])) name_end--;
    size_t name_len = (size_t)(name_end - name_start);
    bool matches = str_ieq_const(name_start, name_len, prop_name);
    if (matches && colon_out) *colon_out = colon;
    return matches;
}

static bool dom_style_decl_value(const char* style_text,
                                    const char* prop_name,
                                    char* out,
                                    size_t out_size) {
    if (out && out_size > 0) out[0] = '\0';
    if (!style_text || !prop_name || !out || out_size == 0) return false;

    const char* seg = style_text;
    while (*seg) {
        const char* end = dom_inline_style_declaration_end(seg);

        const char* colon = nullptr;
        if (dom_style_decl_name_matches(seg, end, prop_name, &colon)) {
                const char* value_start = colon + 1;
                const char* value_end = end;
                while (value_start < value_end &&
                       dom_ascii_space(*value_start)) {
                    value_start++;
                }
                while (value_end > value_start &&
                       dom_ascii_space(value_end[-1])) {
                    value_end--;
                }

                size_t value_len = (size_t)(value_end - value_start);
                if (value_len >= out_size) value_len = out_size - 1;
                str_copy(out, out_size, value_start, value_len);
                return true;
        }

        seg = *end ? end + 1 : end;
    }
    return false;
}

static float dom_parse_positive_css_dimension(const char* value) {
    if (!value) return 0.0f;
    while (dom_ascii_space(*value)) value++;
    if (!*value) return 0.0f;
    char* end = nullptr;
    double parsed = strtod(value, &end);
    if (end == value || parsed <= 0.0) return 0.0f;
    while (end && dom_ascii_space(*end)) end++;
    if (end && *end && !str_istarts_with_cstr(end, "px")) return 0.0f;
    return (float)parsed;
}

static float dom_inline_css_dimension(DomElement* elem,
                                         const char* prop_name) {
    if (!elem || !prop_name) return 0.0f;
    const char* style = elem->get_attribute("style");
    char value[64];
    if (!dom_style_decl_value(style, prop_name, value, sizeof(value))) {
        return 0.0f;
    }
    return dom_parse_positive_css_dimension(value);
}

static float dom_computed_css_dimension(DomElement* elem, bool width_axis) {
    if (!elem) return 0.0f;
    Pool* pool = mem_pool_create(nullptr, MEM_ROLE_CSS, "cssom.dom.computed_dimension");
    if (!pool) return 0.0f;
    CssPropertyCode property = width_axis ? CSS_PROPERTY_WIDTH : CSS_PROPERTY_HEIGHT;
    String* value = dom_provider_call(dom_style_engine_ops(), &DomStyleEngineOps::serialize_computed_value,
        pool, elem, property, 0);
    float result = value ? dom_parse_positive_css_dimension(value->chars) : 0.0f;
    mem_pool_destroy(pool);
    return result;
}

static int64_t dom_headless_dimension(DomElement* elem, bool width_axis) {
    if (!elem) return 0;
    float layout_value = width_axis ? elem->width : elem->height;
    if (layout_value > 0.0f) return (int64_t)(layout_value + 0.5f);

    float css_value = dom_inline_css_dimension(
        elem, width_axis ? "width" : "height");
    if (css_value <= 0.0f) {
        css_value = dom_computed_css_dimension(elem, width_axis);
    }
    if (css_value > 0.0f) return (int64_t)(css_value + 0.5f);

    StrBuf* text = strbuf_new_cap(32);
    dom_collect_text_content((DomNode*)elem, text);
    size_t text_len = text ? text->length : 0;
    if (text) strbuf_free(text);
    // CSSOM View reports zero for an empty auto-sized box; callers such as
    // Raphael use zero to select their own replaced-content fallback size.
    if (width_axis) return text_len > 0 ? (int64_t)text_len : 0;
    return 0;
}

static bool dom_geometry_box_is_absent(DomElement* element) {
    // a detached element has no CSS box, even while its document has pending layout.
    if (!element || !dom_node_is_connected(element)) return true;
    bool committed = dom_ensure_geometry_snapshot(element->doc);
    // layout can run observers that detach the owner or alter its rendered ancestry.
    if (!dom_node_is_connected(element) || layout_noscript_content_suppressed(element) ||
        layout_shadow_suppresses_box(element)) return true;
    if (!committed) return false;
    // SVG descendants can report their painted geometry without a CSS view.
    return strcmp(dom_element_namespace_uri(element), "http://www.w3.org/1999/xhtml") == 0 &&
        (element->view_type == RDT_VIEW_NONE || element->display.outer == CSS_VALUE_CONTENTS ||
         layout_display_is_none(element->display));
}

static int64_t dom_geometry_dimension(DomElement* elem, bool width_axis) {
    // After layout, a missing box cannot acquire dimensions from text or declarations.
    if (dom_geometry_box_is_absent(elem)) return 0;
    float layout_value = width_axis ? elem->width : elem->height;
    if (layout_value > 0.0f) return (int64_t)(layout_value + 0.5f);
    // Load-time scripts execute before the first host-loop commit. A resolved
    // CSS length is a declaration lookup, not a reflow, and lets those scripts
    // initialize against their declared container size without flushing layout.
    return dom_headless_dimension(elem, width_axis);
}

extern "C" float dom_svg_geometry_fallback_dimension(void* element, bool width_axis) {
    return (float)dom_geometry_dimension((DomElement*)element, width_axis);
}

static int64_t dom_geometry_client_start_border(DomElement* elem, bool vertical) {
    if (dom_geometry_box_is_absent(elem) || !elem->bound || !dom_engine_boundary_property(elem)->border) return 0;
    float width = vertical ? dom_engine_boundary_property(elem)->border->width.top
                           : dom_engine_boundary_property(elem)->border->width.left;
    return (int64_t)llroundf(width);
}

// ============================================================================
// Helper: recursive innerHTML serialization
// ============================================================================

static void collect_html_attr_value(const char* value, size_t length, StrBuf* sb) {
    if (!value) return;
    for (const char* p = value; p < value + length; p++) {
        if (*p == '&') strbuf_append_str(sb, "&amp;");
        else if (*p == '"') strbuf_append_str(sb, "&quot;");
        else strbuf_append_char(sb, *p);
    }
}

static void collect_html_text_value(const char* value, size_t length,
                                    StrBuf* sb) {
    if (!value || !sb) return;
    for (size_t i = 0; i < length; i++) {
        unsigned char ch = (unsigned char)value[i];
        if (ch == '&') strbuf_append_str(sb, "&amp;");
        else if (ch == '<') strbuf_append_str(sb, "&lt;");
        else if (ch == '>') strbuf_append_str(sb, "&gt;");
        else if (ch == 0xC2 && i + 1 < length &&
                 (unsigned char)value[i + 1] == 0xA0) {
            // HTML fragment serialization canonicalizes a text-node NBSP to
            // its named reference; emitting the raw code point made editing
            // results disagree with browser innerHTML.
            strbuf_append_str(sb, "&nbsp;");
            i++;
        } else {
            strbuf_append_char(sb, (char)ch);
        }
    }
}

struct DomShadowSerialization {
    bool serializable = false;
    lam::ArrayList<DomElement*> explicit_roots{MEM_CAT_DOM, 0};
};

static void collect_inner_html(DomNode* node, StrBuf* sb,
                               const DomShadowSerialization* shadows = nullptr);

static void collect_html_children(DomElement* element, StrBuf* buffer,
                                  const DomShadowSerialization* shadows) {
    if (DomElement* content = element->template_contents()) element = content;
    DomElement* root = shadows ? element->shadow_root_element() : nullptr;
    const ShadowStyle* state = root ? root->shadow_style() : nullptr;
    if (state) {
        bool selected = shadows->serializable && state->serializable;
        for (DomElement* explicit_root : shadows->explicit_roots)
            if (root == explicit_root) { selected = true; break; }
        if (selected) {
            strbuf_append_str(buffer, state->closed
                ? "<template shadowrootmode=\"closed\"" : "<template shadowrootmode=\"open\"");
            if (state->delegates_focus) strbuf_append_str(buffer, " shadowrootdelegatesfocus=\"\"");
            if (state->serializable) strbuf_append_str(buffer, " shadowrootserializable=\"\"");
            if (state->clonable) strbuf_append_str(buffer, " shadowrootclonable=\"\"");
            if (state->manual_slot_assignment) strbuf_append_str(buffer, " shadowrootslotassignment=\"manual\"");
            strbuf_append_char(buffer, '>');
            collect_html_children(root, buffer, shadows);
            strbuf_append_str(buffer, "</template>");
        }
    }
    for (DomNode* child = dom_first_script_visible_child(element); child;
         child = dom_next_script_visible_sibling(child)) collect_inner_html(child, buffer, shadows);
}

static void collect_inner_html(DomNode* node, StrBuf* sb, const DomShadowSerialization* shadows) {
    if (!node) return;
    if (dom_is_generated_pseudo_node(node)) return;

    if (node->is_text()) {
        DomText* text = node->as_text();
        if (text->text && text->length > 0) {
            DomNode* parent_node = dom_source_parent(node);
            DomElement* parent = parent_node ? parent_node->as_element() : nullptr;
            NameId name = parent ? parent->tag() : NAME_ID_NONE;
            // raw text must round-trip through the shadow template without entity expansion.
            if (parent && name != MARKUP_NAME_TITLE && name != MARKUP_NAME_TEXTAREA &&
                (name != MARKUP_NAME_NOSCRIPT || dom_doc_has_browsing_context(parent->doc)) &&
                !strcmp(dom_element_namespace_uri(parent), "http://www.w3.org/1999/xhtml") &&
                html_is_raw_text_element_id(name, parent->tag_name(), strlen(parent->tag_name()))) {
                strbuf_append_str_n(sb, text->text, text->length);
            } else {
                collect_html_text_value(text->text, text->length, sb);
            }
        }
        return;
    }

    if (node->is_comment()) {
        DomComment* comment = node->as_comment();
        strbuf_append_str(sb, "<!--");
        if (comment->content && comment->length > 0) {
            strbuf_append_str_n(sb, comment->content, comment->length);
        }
        strbuf_append_str(sb, "-->");
        return;
    }

    if (node->is_element()) {
        DomElement* elem = node->as_element();
        const char* uri = dom_element_namespace_uri(elem);
        bool local_tag = !strcmp(uri, "http://www.w3.org/1999/xhtml") ||
            !strcmp(uri, "http://www.w3.org/2000/svg") || !strcmp(uri, "http://www.w3.org/1998/Math/MathML");
        const char* tag = local_tag ? elem->local_name() : elem->tag_name();
        strbuf_append_all(sb, 2, "<", tag);
        DomAttributeIterator iterator = dom_element_attribute_iterator(elem);
        DomAttributeView attribute;
        while (dom_element_next_attribute(&iterator, &attribute)) {
            if (dom_is_internal_attr(attribute.qualified_name)) continue;
            strbuf_append_char(sb, ' ');
            const char* prefix = nullptr;
            const char* name = attribute.qualified_name;
            if (!*attribute.namespace_uri) name = attribute.local_name;
            else if (!strcmp(attribute.namespace_uri, "http://www.w3.org/XML/1998/namespace")) {
                prefix = "xml:"; name = attribute.local_name;
            } else if (!strcmp(attribute.namespace_uri, "http://www.w3.org/2000/xmlns/")) {
                prefix = strcmp(attribute.local_name, "xmlns") ? "xmlns:" : nullptr;
                name = attribute.local_name;
            } else if (!strcmp(attribute.namespace_uri, "http://www.w3.org/1999/xlink")) {
                prefix = "xlink:"; name = attribute.local_name;
            }
            if (prefix) strbuf_append_str(sb, prefix);
            strbuf_append_all(sb, 2, name, "=\"");
            collect_html_attr_value(attribute.value, attribute.value_length, sb);
            strbuf_append_char(sb, '"');
        }
        strbuf_append_char(sb, '>');
        if (dom_serializes_html_void(elem)) return;
        collect_html_children(elem, sb, shadows);
        strbuf_append_all(sb, 2, "</", tag);
        strbuf_append_char(sb, '>');
    }
}

JS_FORWARD_ITEM(dom_xml_serializer_constructor, (void), make_js_undefined, ())

extern "C" Item dom_xml_serializer_serialize_to_string(Item node_item) {
    DomNode* node = (DomNode*)dom_unwrap_element(node_item);
    if (!node) {
        DomDocument* doc = js_document_proxy_doc_from_item(node_item);
        node = doc ? (DomNode*)doc->root : nullptr;
    }
    if (!node) return dom_raise_type_error("XMLSerializer.serializeToString requires a Node");

    // ModelXmlSerializer exports MaxGraph's detached XML trees through this
    // standard DOM API; serializing the live node preserves namespaces and
    // attributes instead of substituting a format-specific graph snapshot.
    StrBuf* sb = strbuf_new_cap(256);
    if (!sb) return ItemError;
    bool serialized = dom_serialize_xml_dom_string(node, sb);
    Item result = serialized ? dom_string_from_view({sb->str ? sb->str : "", sb->length}) : ItemNull;
    strbuf_free(sb);
    return serialized ? result : dom_raise_exception("InvalidStateError", "The node cannot be serialized as XML");
}

static void dom_collapse_selection_before_child_replace(DomElement* elem,
                                                           const char* context) {
    if (!elem) return;
    DocState* state = dom_state_for_nodes((DomNode*)elem, nullptr);
    if (!state || !state->dom_selection ||
        state->dom_selection->range_count == 0) {
        return;
    }
    DomRange* selected_range = state->dom_selection->ranges[0];
    if (!selected_range ||
        (!dom_node_contains((DomNode*)elem, selected_range->start.node) &&
         !dom_node_contains((DomNode*)elem, selected_range->end.node))) {
        return;
    }

    DomBoundary boundary = { (DomNode*)elem, 0 };
    const char* exc = nullptr;
    if (!state_store_set_selection(state, &boundary, &boundary, &exc)) {
        log_debug("dom_collapse_selection_before_child_replace: %s rejected: %s",
                  context ? context : "replace children", exc ? exc : "?");
        state_store_selection_clear(state);
        state_store_caret_clear(state);
        return;
    }
    dom_queue_selectionchange(state->dom_selection);
}



struct DomFragmentInputScope {
    Pool* pool;
    Input* input;

    explicit DomFragmentInputScope(bool temporary)
        : pool(temporary ? mem_pool_create(nullptr, MEM_ROLE_INPUT, "input.dom.fragment") : nullptr),
          input(pool ? Input::create(pool) : nullptr) {}
    ~DomFragmentInputScope() { if (pool) mem_pool_destroy(pool); }
};

// Parse in the context's document without replacing its existing children.
static bool dom_parse_markup_into(DomElement* target, StrView markup,
                                  bool notify_mutation, DomElement* context = nullptr,
                                  bool declarative = false,
                                  DomFragmentScriptMode script_mode = DomFragmentScriptMode::inert) {
    DomDocument* doc = target ? target->doc : nullptr;
    if (!doc || !doc->input) return false;
    if (!context) context = target->shadow_host_element();
    if (!context) context = target;
    // Reactive documents already copy parser nodes into their published DOM.
    // Keep the intermediate HTML tree and its parser storage scoped to this insert.
    bool temporary_source = doc->element_dom_map && doc->page_kind != DOM_PAGE_KIND_HTML;
    DomFragmentInputScope scratch(temporary_source);
    if (temporary_source && !scratch.input) return false;
    Html5Parser* parser = dom_create_fragment_parser(doc, context, scratch.input);
    Html5ParserScope parser_scope(parser);
    if (!parser) return false;
    parser->allow_declarative_shadow_roots = declarative;
    if (!html5_fragment_parse_n(parser, markup.str, markup.length)) return false;
    Element* body_elem = html5_fragment_get_body(parser);
    if (!body_elem) return false;
    for (int64_t i = 0; i < body_elem->length; i++) {
        DomNode* child = dom_build_fragment_node(body_elem->items[i], doc, context, script_mode,
            !temporary_source);
        if (!child || !dom_parser_move_child(target, child)) continue;
        dom_post_insert(target, child, notify_mutation);
        dom_observers_mutation_notify(DOM_JS_MUTATION_CHILD_INSERT,
                                       child, target, nullptr, nullptr);
    }
    return true;
}


static bool dom_replace_inner_html(DomElement* elem, StrView markup,
                                   bool notify_mutation, bool declarative) {
    if (!elem || !markup.str) return false;
    DomElement* template_context = nullptr;
    RootFrame roots(1);
    Rooted<Item> owner(roots, ItemNull);
    if (dom_element_is_html_tag(elem, MARKUP_NAME_TEMPLATE)) {
        // Parse in the template's context and replace the stable, inert contents.
        template_context = elem;
        owner.set(dom_wrap_element(elem));
        elem = dom_template_contents(elem);
    }
    elem = dom_prepare_children_for_mutation(elem);
    if (!elem) return false;
    DomScriptReactionScope script_reactions(elem->doc);

    dom_collapse_selection_before_child_replace(elem, "innerHTML");

    while (elem->first_child) {
        DomNode* child = elem->first_child;
        dom_pre_remove(child, notify_mutation);
        // Observers pin their removedNodes while the wrapper is still live.
        // MarkEditor may retire it as part of the backing deletion below.
        dom_observers_mutation_notify(DOM_JS_MUTATION_CHILD_REMOVE,
                                         child, elem, nullptr, nullptr);
        // Remove each child through both representations. Detaching the DOM
        // list before editing Mark leaves lifecycle pins registered for nodes
        // that MarkEditor subsequently retires.
        if (!dom_remove_backed_child(elem, child)) return false;
        // MarkEditor relinks the surviving wrappers while removing a backing
        // child. Re-read first_child rather than retaining next_sibling, which
        // may have been retired by that relink.
    }

    if (markup.length || elem->tag() == MARKUP_NAME_HTML) {
        if (!dom_parse_markup_into(elem, markup, notify_mutation, template_context, declarative)) return false;
    }

    dom_register_named_elements(elem);
    if (notify_mutation) {
        // innerHTML replaces children under the same parent; preserving the
        // remove/insert records avoids broad TREE_REPLACE fallback for local edits.
        dom_mutation_notify();
    }
    log_debug("dom_replace_inner_html: replaced <%s>",
              elem->tag_name() ? elem->tag_name() : "?");
    return true;
}

Item dom_set_html_unsafe(Item receiver, Item markup, Item options, bool shadow) {
    JS_ROOTS(roots, owner, receiver, source, markup, dictionary, options);
    DomNode* node = (DomNode*)dom_unwrap_element(owner.get());
    DomElement* element = node ? node->as_element() : nullptr;
    if (!element || (shadow ? !element->shadow_host_element() : !dom_is_element(owner.get())))
        return dom_raise_type_error(shadow ? "ShadowRoot receiver required" : "Element receiver required");
    source.set(js_to_string(source.get()));
    JS_RETURN_IF_ERROR(source.get());
    JS_RETURN_IF_ERROR(dom_check_unsafe_html_options(dictionary.get()));
    return dom_replace_inner_html(element, strview_init(source.get().get_chars(), source.get().get_len()), true, true)
        ? make_js_undefined() : ItemError;
}

// ES39 core `parse_fragment(context, markup)`: the markup is parsed in the
// context node's document and returned as a detached fragment. The innerHTML
// derivation (set_inner_html) is "remove children; parse_fragment; append",
// and this is the parse step of it, on the same loop the setter uses.
static Item dom_parse_fragment(Item context, Item markup, DomFragmentScriptMode script_mode) {
    RootFrame roots(3);
    Rooted<Item> owner(roots, context), source(roots, markup), result(roots, ItemNull);
    DomNode* ctx = (DomNode*)dom_unwrap_element(owner.get());
    DomDocument* doc = ctx && ctx->is_element() ? ((DomElement*)ctx)->doc : nullptr;
    if (!doc || get_type_id(source.get()) != LMD_TYPE_STRING) return ItemNull;
    DomElement* fragment = dom_document_fragment_create(doc);
    if (!fragment) return ItemNull;
    // element construction can reenter script and collect an unpublished fragment (D6.3.3).
    result.set(dom_wrap_element(fragment));
    {
        DomScriptReactionScope script_reactions(doc);
        if (!dom_parse_markup_into(fragment, strview_init(source.get().get_chars(), source.get().get_len()), false,
                ctx->as_element(), false, script_mode)) return ItemNull;
    }
    return result.get();
}

extern "C" Item dom_core_parse_fragment(Item context, Item markup) {
    return dom_parse_fragment(context, markup, DomFragmentScriptMode::inert);
}

static Item dom_parse_insertion_fragment(Item start, Item markup, DomFragmentScriptMode script_mode) {
    RootFrame roots(3);
    Rooted<Item> boundary(roots, start), source(roots, markup), context(roots, ItemNull);
    DomNode* node = (DomNode*)dom_unwrap_element(boundary.get());
    DomDocument* doc = dom_node_ancestor_document(node);
    if (!doc) return ItemNull;
    if (doc->xml_document)
        return dom_raise_named("NotSupportedError", "XML fragment parsing is unsupported");
    if (dom_is_element(boundary.get())) context.set(boundary.get());
    else if (node->is_text() || node->node_type == DOM_NODE_COMMENT)
        context.set(dom_parent_element_or_null(node));
    DomElement* element = (DomElement*)dom_unwrap_element(context.get());
    // Document/fragment starts and the HTML root use a fresh body, leaving the range untouched.
    if (!element || dom_element_is_html_tag(element, MARKUP_NAME_HTML)) {
        element = (DomElement*)dom_create_backed_element_bridge(doc, "body");
        if (!element) return ItemNull;
        context.set(dom_wrap_element(element));
    }
    return dom_parse_fragment(context.get(), source.get(), script_mode);
}

extern "C" Item dom_parse_contextual_fragment(Item start, Item markup) {
    // contextual scripts are prepared on later insertion; HTML setters keep their inert mode.
    return dom_parse_insertion_fragment(start, markup, DomFragmentScriptMode::dynamic);
}

static Item dom_markup_for_assignment(Item value) {
    // innerHTML and outerHTML use LegacyNullToEmptyString before parsing.
    return value.item == ITEM_NULL ? js_name_item("") : js_to_string(value);
}

static Item dom_set_outer_html(Item receiver, Item value) {
    RootFrame roots(5);
    Rooted<Item> owner(roots, receiver), assigned(roots, value);
    Rooted<Item> markup(roots, dom_markup_for_assignment(assigned.get()));
    Rooted<Item> parent(roots, ItemNull), fragment(roots, ItemNull);
    JS_RETURN_IF_ERROR(markup.get());
    DomElement* element = (DomElement*)dom_unwrap_element(owner.get());
    if (!element || !element->doc) return ItemError;
    parent.set(dom_parent_node_or_null(element));
    if (parent.get().item == ItemNull.item) return assigned.get();
    Item kind = dom_core_node_type(parent.get());
    if (get_type_id(kind) == LMD_TYPE_INT && it2i(kind) == 9)
        return dom_raise_named("NoModificationAllowedError", "Cannot replace the document element with outerHTML");
    if (element->doc->xml_document)
        return dom_raise_named("NotSupportedError", "XML fragment parsing is unsupported");

    // use the actual parent for table and foreign-content contexts. A fragment
    // parent uses the existing body-context fallback and keeps scripts inert.
    DomScriptReactionScope script_reactions(element->doc);
    fragment.set(dom_is_element(parent.get())
        ? dom_parse_fragment(parent.get(), markup.get(), DomFragmentScriptMode::inert)
        : dom_parse_insertion_fragment(parent.get(), markup.get(), DomFragmentScriptMode::inert));
    JS_RETURN_IF_ERROR(fragment.get());
    if (fragment.get().item == ItemNull.item) return ItemError;
    Item result = dom_core_replace_child(parent.get(), fragment.get(), owner.get());
    JS_RETURN_IF_ERROR(result);
    return result.item == ItemNull.item ? ItemError : assigned.get();
}

static Item dom_replace_children(Item parent_item, Item* args, int argc);

static bool dom_replace_text_content(DomElement* elem, Item text) {
    if (!elem || get_type_id(text) != LMD_TYPE_STRING) return false;
    // replace-all owns a single childList record, including both removed and added nodes.
    RootFrame roots(2);
    // keep the original length and root the value while wrapping the parent.
    bool has_text = text.get_len() != 0;
    Rooted<Item> replacement(roots, text);
    Rooted<Item> parent(roots, dom_wrap_element(elem));
    Item argument = replacement.get();
    if (item_is_error(dom_replace_children(parent.get(), &argument, has_text ? 1 : 0))) return false;
    // Stylesheet text changes CSS globally; ordinary text is subtree-local.
    DomJsMutationKind kind = elem->tag_name() && str_icmp_cstr(elem->tag_name(), "style") == 0
        ? DOM_JS_MUTATION_STYLE : DOM_JS_MUTATION_TEXT;
    // style text needs reparsing even though its mutation is classified as STYLE.
    if (kind == DOM_JS_MUTATION_STYLE) radiant_dom_record_inline_stylesheet_owner(elem->doc, elem);
    dom_mutation_notify(kind, (DomNode*)elem, (DomNode*)elem);
    return true;
}

static DomElement* dom_parse_html_fragment(DomDocument* doc,
                                              StrView markup, DomElement* context,
                                              DomFragmentScriptMode script_mode = DomFragmentScriptMode::inert) {
    if (!doc || !doc->input || !markup.str) return nullptr;

    Html5Parser* parser = dom_create_fragment_parser(doc, context);
    Html5ParserScope parser_scope(parser);
    if (!parser) return nullptr;
    // a parser-owned write insertion point inherits the navigation opt-in.
    parser->allow_declarative_shadow_roots =
        script_mode == DomFragmentScriptMode::parser_inserted && doc->js.write_cursor;
    if (!html5_fragment_parse_n(parser, markup.str, markup.length)) return nullptr;
    Element* body_elem = html5_fragment_get_body(parser);
    if (!body_elem) return nullptr;

    DomElement* fragment = dom_document_fragment_create(doc);
    if (!fragment) return nullptr;
    for (int64_t i = 0; i < body_elem->length; i++) {
        DomNode* child = dom_build_fragment_node(body_elem->items[i], doc, context, script_mode);
        if (child) ((DomNode*)fragment)->append_child(child);
    }
    return fragment;
}

// F14.1: the DOM package owns the command decision; this remains only as the
// parse-and-splice mechanism behind radiant.dom_insert_html.
extern "C" bool dom_exec_insert_html(DomDocument* doc, const char* html_str) {
    if (!doc || !html_str) return false;
    DocState* state = doc->state ? doc->state : dom_current_state();
    DomSelection* selection = state ? state->dom_selection : nullptr;
    if (!selection || selection->range_count == 0 || !selection->ranges[0]) {
        return false;
    }
    DomRange* range = selection->ranges[0];
    if (!range->start.node || !range->end.node) return false;

    DomNode* context_node = range->start.node;
    if (!context_node->is_element()) context_node = context_node->parent;
    DomElement* context = context_node && context_node->is_element() ? context_node->as_element() : nullptr;
    DomElement* fragment = dom_parse_html_fragment(doc, strview_init(html_str, strlen(html_str)), context);
    if (!fragment) return false;

    ArrayList* inserted = arraylist_new(8);
    if (!inserted) return false;
    for (DomNode* child = fragment->first_child; child; child = child->next_sibling) {
        if (!arraylist_append(inserted, child)) {
            arraylist_free(inserted);
            return false;
        }
    }

    bool replaced_selection = !dom_range_collapsed(range);
    DomNode* replace_root = replaced_selection ? dom_range_common_ancestor(range) : nullptr;
    const char* exception = nullptr;
    if (replaced_selection && !dom_range_delete_contents(range, &exception)) {
        arraylist_free(inserted);
        return false;
    }
    if (inserted->length > 0 &&
        !dom_range_insert_node(range, (DomNode*)fragment, &exception)) {
        arraylist_free(inserted);
        return false;
    }

    if (replaced_selection && replace_root) {
        dom_mutation_notify(DOM_JS_MUTATION_TREE_REPLACE,
                               replace_root, replace_root);
    }
    for (int i = 0; i < inserted->length; i++) {
        DomNode* child = (DomNode*)inserted->data[i];
        dom_mutation_notify(DOM_JS_MUTATION_CHILD_INSERT, child, child->parent);
    }

    if (inserted->length > 0) {
        DomNode* last = (DomNode*)inserted->data[inserted->length - 1];
        uint32_t end = dom_node_boundary_length(last);
        if (!dom_engine_selection_collapse(selection, last, end, &exception)) {
            arraylist_free(inserted);
            return false;
        }
        dom_queue_selectionchange(selection);
    }
    arraylist_free(inserted);
    return true;
}

extern "C" bool dom_engine_exec_command(void* document, const char* command,
                                        const char* value);

// F14.1/ES20: `document.execCommand` is now a thin dispatch into the dom
// package's command set. It used to implement exactly one command here —
// `insertHTML` — which meant Cmd+B and `execCommand('bold')` could not share an
// implementation because only one of them had one. The package owns the command
// set for both entry points; this only converts the arguments.
extern "C" Item dom_document_exec_command_bridge(Item command_item,
                                                      Item value_item) {
    JS_ROOTS(roots,
        command_root, command_item,
        value_root, value_item,
        string_root, js_to_string(value_root.get()));
    const char* command = fn_to_cstr(command_root.get());
    const char* value = fn_to_cstr(string_root.get());
    if (!command || !*command) return (Item){.item = ITEM_FALSE};

    // Owned copies: the package may parse a fragment or splice a text node, and
    // both can move the heap out from under a JS string the roots only pin in
    // place, not in address.
    char* stable_command = mem_strdup(command, MEM_CAT_JS_RUNTIME);
    char* stable_value = mem_strdup(value ? value : "", MEM_CAT_JS_RUNTIME);
    bool handled = false;
    if (stable_command && stable_value) {
        handled = dom_engine_exec_command(dom_get_document(), stable_command,
                                           stable_value);
    }
    mem_free(stable_command);
    mem_free(stable_value);
    return (Item){.item = b2it(handled ? 1 : 0)};
}

// D10.2.1: DOM only coerces the public queryCommand* arguments and forwards
// them to the package behavior boundary.  Command support/state stays out of
// this IDL bridge, so execution and every query share one package registry.
extern "C" Item dom_document_query_command_bridge(Item command_item,
                                                    Item kind_item) {
    JS_ROOTS(roots,
        command_root, command_item,
        kind_root, kind_item);
    const char* command = fn_to_cstr(command_root.get());
    const char* kind = fn_to_cstr(kind_root.get());
    if (!command || !*command || !kind || !*kind) return ItemNull;
    char* stable_command = mem_strdup(command, MEM_CAT_JS_RUNTIME);
    char* stable_kind = mem_strdup(kind, MEM_CAT_JS_RUNTIME);
    Item result = ItemNull;
    if (stable_command && stable_kind) {
        result = dom_engine_query_command(dom_get_document(), stable_kind,
                                           stable_command);
    }
    mem_free(stable_kind);
    mem_free(stable_command);
    return result;
}

// ============================================================================
// Helper: get uppercase tag name (per DOM spec)
// ============================================================================

static String* uppercase_tag_name(const char* tag_name) {
    if (!tag_name) return heap_create_name("");
    size_t len = strlen(tag_name);
    // allocate temp on stack for short names
    char buf[64];
    char* upper = (len < sizeof(buf)) ? buf : (char*)mem_alloc(len + 1, MEM_CAT_JS_RUNTIME);
    str_to_upper(upper, tag_name, len);
    upper[len] = '\0';
    String* result = heap_create_name(upper);
    if (upper != buf) mem_free(upper);
    return result;
}

static DomElement* dom_html_element_receiver(Item receiver);

static int64_t dom_text_measure(DomNode* node) {
    if (!node) return 0;
    if (node->is_text()) {
        return (int64_t)dom_text_utf16_length(node->as_text());
    }
    if (!node->is_element()) return 0;
    int64_t total = 0;
    for (DomNode* child = node->as_element()->first_child; child;
         child = child->next_sibling) {
        total += dom_text_measure(child);
    }
    return total;
}

static bool dom_text_offset_before_node(DomNode* node, DomNode* target,
                                           int64_t* offset) {
    if (!node || !target || !offset) return false;
    if (node == target) return true;
    if (node->is_text()) {
        *offset += (int64_t)dom_text_utf16_length(node->as_text());
        return false;
    }
    if (!node->is_element()) return false;
    for (DomNode* child = node->as_element()->first_child; child;
         child = child->next_sibling) {
        if (dom_text_offset_before_node(child, target, offset))
            return true;
    }
    return false;
}

static DomElement* dom_inline_offset_scope(DomElement* elem) {
    DomElement* fallback = elem && elem->parent && elem->parent->is_element()
        ? elem->parent->as_element() : nullptr;
    for (DomNode* current = elem ? elem->parent : nullptr; current;
         current = current->parent) {
        if (!current->is_element()) continue;
        DomElement* current_elem = current->as_element();
        const char* editable =
            current_elem->get_attribute("contenteditable");
        if (editable) return current_elem;
        if (current_elem->tag_name() &&
            str_icmp_cstr(current_elem->tag_name(), "body") == 0) {
            return current_elem;
        }
    }
    return fallback;
}

static int64_t dom_synthetic_inline_offset_left(DomElement* elem) {
    if (!elem) return 0;
    DomElement* scope = dom_inline_offset_scope(elem);
    if (!scope) return 0;
    int64_t offset = 0;
    if (!dom_text_offset_before_node((DomNode*)scope, (DomNode*)elem,
                                        &offset)) {
        return 0;
    }
    int64_t width = dom_text_measure((DomNode*)elem);
    return offset > 0 || width > 0 ? offset : 0;
}

// ============================================================================
// Document Method Dispatcher
// ============================================================================

static Item dom_create_document_fragment(DomDocument* doc) {
    if (!doc || !doc->input) return ItemNull;

    // A fragment owns no Mark tree: its children are moved into the destination
    // element, which is the sole owner of their persistent backing entries.
    DomElement* fragment = dom_document_fragment_create(doc);
    return fragment ? dom_wrap_element(fragment) : ItemNull;
}

static const char* JS_TRAVERSAL_ROOT = "__lambda_tree_walker_root";
static const char* JS_TREE_WALKER_CURRENT = "currentNode";
static const char* JS_TREE_WALKER_WHAT_TO_SHOW = "whatToShow";
static const char* JS_TRAVERSAL_FILTER = "__lambda_tree_walker_filter";
static const char* JS_TRAVERSAL_ACTIVE = "__lambda_tree_walker_active";

enum JsDomTreeWalkerStep {
    JS_TREE_WALKER_STEP_NEXT_NODE = 0,
    JS_TREE_WALKER_STEP_FIRST_CHILD,
    JS_TREE_WALKER_STEP_NEXT_SIBLING,
    JS_TREE_WALKER_STEP_PARENT_NODE,
};

static uint32_t dom_traversal_node_mask(DomNode* node) {
    if (!node) return 0;
    uint32_t node_type = node->is_text() ? 3u : (uint32_t)node->node_type;
    if (node_type == 0 || node_type > 32) return 0;
    return 1u << (node_type - 1u);
}
static Item dom_traversal_filter(Item walker, DomNode* node, uint32_t what_to_show) {
    RootFrame roots(5);
    Rooted<Item> walker_root(roots, walker);
    Rooted<Item> filter_root(roots, ItemNull), method_root(roots, ItemNull);
    Rooted<Item> node_root(roots, ItemNull), result_root(roots, ItemNull);
    if (js_is_truthy(dom_realm_get_name(walker_root.get(), JS_TRAVERSAL_ACTIVE)))
        return dom_raise_named("InvalidStateError", "NodeFilter is already active");
    if (!(dom_traversal_node_mask(node) & what_to_show)) return {.item = i2it(3)};
    filter_root.set(dom_realm_get_name(walker_root.get(), JS_TRAVERSAL_FILTER));
    if (filter_root.get().item == ITEM_NULL || is_js_undefined(filter_root.get()))
        return {.item = i2it(1)};
    // the walker retains its callback; precise roots protect callback/getter allocations (D6.3.3).
    node_root.set(dom_wrap_element(node));
    dom_realm_set_name(walker_root.get(), JS_TRAVERSAL_ACTIVE, {.item = ITEM_TRUE});
    bool function_filter = dom_realm_is_callable(filter_root.get());
    method_root.set(function_filter ? filter_root.get()
        : dom_realm_get_name(filter_root.get(), "acceptNode"));
    if (item_is_error(method_root.get())) result_root.set(method_root.get());
    else if (!dom_realm_is_callable(method_root.get()))
        result_root.set(dom_realm_throw_type_error("NodeFilter.acceptNode is not callable"));
    else {
        Item argument = node_root.get();
        result_root.set(dom_realm_call(method_root.get(),
            function_filter ? make_js_undefined() : filter_root.get(), &argument, 1));
        if (!item_is_error(result_root.get())) result_root.set(js_to_number(result_root.get()));
        if (!item_is_error(result_root.get()))
            result_root.set({.item = i2it((uint16_t)js_to_int32(it2d(result_root.get())))});
    }
    // exceptions must not leave later traversal permanently reentrant.
    dom_realm_set_name(walker_root.get(), JS_TRAVERSAL_ACTIVE, {.item = ITEM_FALSE});
    return result_root.get();
}

static DomNode* dom_traversal_first_child_raw(DomNode* node) {
    if (!node || !node->is_element()) return nullptr;
    return dom_first_script_visible_child(node->as_element());
}

static DomNode* dom_traversal_next_raw(DomNode* root, DomNode* current) {
    if (!root || !current) return nullptr;
    DomNode* child = dom_traversal_first_child_raw(current);
    if (child) return child;
    return dom_next_after_subtree(root, current);
}

static Item dom_tree_walker_find_forward(Item walker, DomNode* boundary,
                                          DomNode* first, uint32_t what_to_show) {
    RootFrame roots(3);
    Rooted<Item> walker_root(roots, walker), result_root(roots, ItemNull), node_root(roots, ItemNull);
    for (DomNode* node = first; node;) {
        node_root.set(dom_wrap_element(node));
        result_root.set(dom_traversal_filter(walker_root.get(), node, what_to_show));
        if (item_is_error(result_root.get())) return result_root.get();
        int64_t result = it2i(result_root.get());
        if (result == 1) return node_root.get();
        // reject prunes a subtree; skip only hides its own node (DOM Traversal §6).
        node = result == 2 ? dom_next_after_subtree(boundary, node)
            : dom_traversal_next_raw(boundary, node);
    }
    return ItemNull;
}

static Item dom_tree_walker_find_parent(Item walker, Item current, DomNode* root, uint32_t what_to_show) {
    RootFrame roots(2);
    Rooted<Item> walker_root(roots, walker), candidate(roots, current);
    for (DomNode* node = (DomNode*)dom_unwrap_element(candidate.get()); node && node != root;) {
        candidate.set(dom_core_parent_node(candidate.get()));
        JS_RETURN_IF_ERROR(candidate.get());
        node = (DomNode*)dom_unwrap_element(candidate.get());
        if (!node) break;
        Item result = dom_traversal_filter(walker_root.get(), node, what_to_show);
        JS_RETURN_IF_ERROR(result);
        // reject and skip both continue upward, after giving the root its own filter check.
        if (it2i(result) == 1) return candidate.get();
    }
    return ItemNull;
}

static Item dom_tree_walker_advance(Item walker_item, JsDomTreeWalkerStep step) {
    if (!dom_realm_object_has_class(walker_item, JS_CLASS_TREE_WALKER)) {
        return dom_realm_throw_type_error("Illegal TreeWalker receiver");
    }
    JS_ROOTS(roots, walker_root, walker_item, root_root, ItemNull,
        current_root, ItemNull, node_root, ItemNull);
    // node wrappers lease their native owners and may move while another
    // property getter collects; retain both until traversal finishes (D6.3.5).
    root_root.set(dom_realm_get_name(walker_root.get(), JS_TRAVERSAL_ROOT));
    current_root.set(dom_realm_get_name(walker_root.get(), JS_TREE_WALKER_CURRENT));
    DomNode* root = (DomNode*)dom_unwrap_element(root_root.get());
    DomNode* current = (DomNode*)dom_unwrap_element(current_root.get());
    if (!root || !current) return ItemNull;

    uint32_t what_to_show = dom_to_u32(
        dom_realm_get_name(walker_root.get(), JS_TREE_WALKER_WHAT_TO_SHOW));
    if (step == JS_TREE_WALKER_STEP_PARENT_NODE) {
        node_root.set(dom_tree_walker_find_parent(walker_root.get(), current_root.get(), root, what_to_show));
    } else if (step == JS_TREE_WALKER_STEP_NEXT_SIBLING) {
        for (DomNode* node = current; node && node != root;) {
            DomNode* parent = node->parent;
            if (!parent) break;
            node_root.set(dom_tree_walker_find_forward(walker_root.get(), parent,
                node->next_sibling, what_to_show));
            if (item_is_error(node_root.get())) return node_root.get();
            if (node_root.get().item != ITEM_NULL) break;
            node = parent;
            if (node == root) break;
            node_root.set(dom_traversal_filter(walker_root.get(), node, what_to_show));
            if (item_is_error(node_root.get())) return node_root.get();
            bool visible_parent = it2i(node_root.get()) == 1;
            node_root.set(ItemNull);
            if (visible_parent) break;
        }
    } else {
        DomNode* boundary = step == JS_TREE_WALKER_STEP_FIRST_CHILD ? current : root;
        DomNode* first = step == JS_TREE_WALKER_STEP_FIRST_CHILD
            ? dom_traversal_first_child_raw(current) : dom_traversal_next_raw(root, current);
        node_root.set(dom_tree_walker_find_forward(walker_root.get(), boundary, first, what_to_show));
    }
    if (item_is_error(node_root.get()) || node_root.get().item == ITEM_NULL) return node_root.get();
    dom_realm_set_name(walker_root.get(), JS_TREE_WALKER_CURRENT, node_root.get());
    return node_root.get();
}

#define JS_DOM_TREE_WALKER_METHOD(name, step) \
static Item name(void) { \
    return dom_tree_walker_advance(dom_realm_receiver(), step); \
}
JS_DOM_TREE_WALKER_METHOD(dom_tree_walker_next_node_method,
    JS_TREE_WALKER_STEP_NEXT_NODE)
JS_DOM_TREE_WALKER_METHOD(dom_tree_walker_first_child_method,
    JS_TREE_WALKER_STEP_FIRST_CHILD)
JS_DOM_TREE_WALKER_METHOD(dom_tree_walker_next_sibling_method,
    JS_TREE_WALKER_STEP_NEXT_SIBLING)
JS_DOM_TREE_WALKER_METHOD(dom_tree_walker_parent_node_method,
    JS_TREE_WALKER_STEP_PARENT_NODE)
#undef JS_DOM_TREE_WALKER_METHOD

static Item dom_tree_walker_filter_get(void) {
    Item receiver = dom_realm_receiver();
    if (!dom_realm_object_has_class(receiver, JS_CLASS_TREE_WALKER))
        return dom_realm_throw_type_error("Illegal TreeWalker receiver");
    return dom_realm_get_name(receiver, JS_TRAVERSAL_FILTER);
}

extern "C" void dom_tree_walker_install_interface(Item prototype) {
    RootFrame roots(3);
    Rooted<Item> prototype_root(roots, prototype);
    if (!roots.valid()) return;
    Rooted<Item> getter_root(roots, dom_realm_new_function(dom_tree_walker_filter_get));
    Rooted<Item> name_root(roots, js_string_key("filter"));
    dom_realm_install_accessor(prototype_root.get(), name_root.get(), getter_root.get(), ItemNull, 0);
    dom_realm_install_method(prototype_root.get(), "nextNode", dom_tree_walker_next_node_method);
    dom_realm_install_method(prototype_root.get(), "firstChild", dom_tree_walker_first_child_method);
    dom_realm_install_method(prototype_root.get(), "nextSibling", dom_tree_walker_next_sibling_method);
    dom_realm_install_method(prototype_root.get(), "parentNode", dom_tree_walker_parent_node_method);
}

extern "C" Item dom_create_tree_walker_filtered_bridge(Item root_item, Item what_to_show_item, Item filter_item) {
    if (!dom_unwrap_element(root_item)) return ItemNull;
    RootFrame roots(4);
    Rooted<Item> root_root(roots, root_item), filter_root(roots, filter_item);
    if (is_js_undefined(filter_root.get())) filter_root.set(ItemNull);
    if (filter_root.get().item != ITEM_NULL && !js_is_object_value(filter_root.get()))
        return dom_realm_throw_type_error("NodeFilter must be an object");
    Rooted<Item> walker_root(roots, dom_realm_new_object_of_class(JS_CLASS_TREE_WALKER));
    if (walker_root.get().item == ItemNull.item) return ItemNull;
    uint32_t what_to_show = is_js_undefined(what_to_show_item)
        ? UINT32_MAX : dom_to_u32(what_to_show_item);
    dom_realm_set_name(walker_root.get(), JS_TRAVERSAL_ROOT, root_root.get());
    dom_realm_set_name(walker_root.get(), JS_TREE_WALKER_CURRENT, root_root.get());
    dom_realm_set_name(walker_root.get(), JS_TREE_WALKER_WHAT_TO_SHOW,
                    (Item){.item = i2it((int64_t)what_to_show)});
    dom_realm_set_name(walker_root.get(), JS_TRAVERSAL_FILTER, filter_root.get());
    dom_realm_set_name(walker_root.get(), JS_TRAVERSAL_ACTIVE, {.item = ITEM_FALSE});
    // captured prototype methods operate on the actual native walker receiver;
    // per-instance bound callbacks hid the WebIDL surface (D3.4.7, D7.2.2).
    dom_bind_interface_prototype(dom_realm_global(), walker_root.get(), "TreeWalker");
    return walker_root.get();
}

extern "C" Item dom_create_tree_walker_bridge(Item root_item, Item what_to_show_item) {
    // preserve the published two-argument catalog slot; filtering appends its own entry.
    return dom_create_tree_walker_filtered_bridge(root_item, what_to_show_item, ItemNull);
}


static const char* JS_ITERATOR_REFERENCE = "__lambda_iterator_reference";
static const char* JS_ITERATOR_BEFORE = "__lambda_iterator_before";
static const char* JS_ITERATOR_CANDIDATE = "__lambda_iterator_candidate";
static const char* JS_ITERATOR_CANDIDATE_BEFORE = "__lambda_iterator_candidate_before";
static const char* JS_ITERATOR_MASK = "__lambda_iterator_mask";

static DomNode* dom_traversal_previous_raw(DomNode* root, DomNode* node) {
    if (!node || node == root) return nullptr;
    DomNode* previous = dom_prev_script_visible_sibling(node);
    if (!previous) return node->parent;
    while (previous->is_element()) {
        DomNode* last = dom_last_script_visible_child(previous->as_element());
        if (!last) break;
        previous = last;
    }
    return previous;
}

static void dom_iterator_set_pointer(Item iterator, const char* node_key,
        const char* before_key, Item node, bool before) {
    JS_ROOTS(roots, held, iterator, wrapped, node);
    dom_realm_set_name(held.get(), node_key, wrapped.get());
    dom_realm_set_name(held.get(), before_key, {.item = b2it(before)});
}

static void dom_iterator_adjust_pointer(Item iterator, DomNode* root,
        DomNode* removed, const char* node_key, const char* before_key) {
    JS_ROOTS(roots, held, iterator, reference, dom_realm_get_name(iterator, node_key));
    DomNode* node = (DomNode*)dom_unwrap_element(reference.get());
    if (!node || !dom_node_contains(removed, node) || dom_node_contains(removed, root)) return;
    bool before = js_is_truthy(dom_realm_get_name(held.get(), before_key));
    DomNode* next = before ? dom_next_after_subtree(root, removed) : nullptr;
    reference.set(dom_wrap_element(next ? next : dom_traversal_previous_raw(root, removed)));
    dom_iterator_set_pointer(held.get(), node_key, before_key, reference.get(), next != nullptr);
}

static Item dom_node_iterator_state(Item iterator) {
    if (!dom_realm_object_has_class(iterator, JS_CLASS_NODE_ITERATOR))
        return dom_realm_throw_type_error("Illegal NodeIterator receiver");
    JS_ROOTS(roots, owner, iterator, registry, js_runtime_state.dom.node_iterators);
    return js_collection_method(registry.get().array->items[0], 1, owner.get(), ItemNull);
}

static void dom_node_iterators_pre_remove(DomNode* child) {
    if (!child || !child->parent || !js_active_runtime_state ||
            get_type_id(js_runtime_state.dom.node_iterators) != LMD_TYPE_ARRAY) return;
    JS_ROOTS(roots, registry, js_runtime_state.dom.node_iterators,
        iterator, ItemNull, state, ItemNull, root_wrapper, ItemNull);
    // weak entries preserve live cursors without retaining abandoned iterators (D6.3.3).
    int64_t kept = 1;
    for (int64_t i = 1; i < registry.get().array->length; ++i) {
        iterator.set(js_weakref_deref(registry.get().array->items[i]));
        if (is_js_undefined(iterator.get())) continue;
        registry.get().array->items[kept++] = registry.get().array->items[i];
        state.set(dom_node_iterator_state(iterator.get()));
        root_wrapper.set(dom_realm_get_name(state.get(), JS_TRAVERSAL_ROOT));
        DomNode* root = (DomNode*)dom_unwrap_element(root_wrapper.get());
        if (!root) continue;
        dom_iterator_adjust_pointer(state.get(), root, child,
            JS_ITERATOR_REFERENCE, JS_ITERATOR_BEFORE);
        // a filter can remove its own candidate before returning (DOM Traversal §6.1).
        dom_iterator_adjust_pointer(state.get(), root, child,
            JS_ITERATOR_CANDIDATE, JS_ITERATOR_CANDIDATE_BEFORE);
    }
    for (int64_t i = kept; i < registry.get().array->length; ++i)
        registry.get().array->items[i] = ItemNull;
    registry.get().array->length = kept;
}

static Item dom_node_iterator_advance(bool forward) {
    Item receiver = dom_realm_receiver();
    if (!dom_realm_object_has_class(receiver, JS_CLASS_NODE_ITERATOR))
        return dom_realm_throw_type_error("Illegal NodeIterator receiver");
    JS_ROOTS(roots, owner, receiver, iterator, dom_node_iterator_state(receiver), root_wrapper, ItemNull,
        candidate, ItemNull, result, ItemNull, filtered, ItemNull);
    if (js_is_truthy(dom_realm_get_name(iterator.get(), JS_TRAVERSAL_ACTIVE)))
        return dom_raise_named("InvalidStateError", "NodeFilter is already active");
    root_wrapper.set(dom_realm_get_name(iterator.get(), JS_TRAVERSAL_ROOT));
    candidate.set(dom_realm_get_name(iterator.get(), JS_ITERATOR_REFERENCE));
    bool before = js_is_truthy(dom_realm_get_name(iterator.get(), JS_ITERATOR_BEFORE));
    dom_iterator_set_pointer(iterator.get(), JS_ITERATOR_CANDIDATE,
        JS_ITERATOR_CANDIDATE_BEFORE, candidate.get(), before);
    uint32_t mask = dom_to_u32(dom_realm_get_name(iterator.get(), JS_ITERATOR_MASK));
    DomNode* root = (DomNode*)dom_unwrap_element(root_wrapper.get());
    while (true) {
        candidate.set(dom_realm_get_name(iterator.get(), JS_ITERATOR_CANDIDATE));
        DomNode* node = (DomNode*)dom_unwrap_element(candidate.get());
        before = js_is_truthy(dom_realm_get_name(iterator.get(), JS_ITERATOR_CANDIDATE_BEFORE));
        if (before != forward) {
            node = forward ? dom_traversal_next_raw(root, node) : dom_traversal_previous_raw(root, node);
            if (!node) break;
            candidate.set(dom_wrap_element(node));
        }
        dom_iterator_set_pointer(iterator.get(), JS_ITERATOR_CANDIDATE,
            JS_ITERATOR_CANDIDATE_BEFORE, candidate.get(), !forward);
        filtered.set(dom_traversal_filter(iterator.get(), node, mask));
        if (item_is_error(filtered.get())) { result.set(filtered.get()); break; }
        // reject and skip both continue through descendants for NodeIterator.
        if (it2i(filtered.get()) == 1) {
            result.set(candidate.get());
            candidate.set(dom_realm_get_name(iterator.get(), JS_ITERATOR_CANDIDATE));
            before = js_is_truthy(dom_realm_get_name(iterator.get(), JS_ITERATOR_CANDIDATE_BEFORE));
            dom_iterator_set_pointer(iterator.get(), JS_ITERATOR_REFERENCE,
                JS_ITERATOR_BEFORE, candidate.get(), before);
            break;
        }
    }
    dom_realm_set_name(iterator.get(), JS_ITERATOR_CANDIDATE, ItemNull);
    return result.get();
}

static Item dom_node_iterator_next() { return dom_node_iterator_advance(true); }
static Item dom_node_iterator_previous() { return dom_node_iterator_advance(false); }
static Item dom_node_iterator_detach() {
    if (!dom_realm_object_has_class(dom_realm_receiver(), JS_CLASS_NODE_ITERATOR))
        return dom_realm_throw_type_error("Illegal NodeIterator receiver");
    return make_js_undefined();
}

static Item dom_node_iterator_property(const char* key) {
    Item receiver = dom_realm_receiver();
    JS_ROOTS(roots, owner, receiver, state, dom_node_iterator_state(receiver));
    return item_is_error(state.get()) ? state.get() : dom_realm_get_name(state.get(), key);
}
#define DOM_ITERATOR_GETTER(name, key) \
static Item dom_node_iterator_get_##name() { return dom_node_iterator_property(key); }
DOM_ITERATOR_GETTER(root, JS_TRAVERSAL_ROOT)
DOM_ITERATOR_GETTER(reference, JS_ITERATOR_REFERENCE)
DOM_ITERATOR_GETTER(before, JS_ITERATOR_BEFORE)
DOM_ITERATOR_GETTER(mask, JS_ITERATOR_MASK)
DOM_ITERATOR_GETTER(filter, JS_TRAVERSAL_FILTER)
#undef DOM_ITERATOR_GETTER

extern "C" void dom_node_iterator_install_interface(Item prototype) {
    JS_ROOTS(roots, held, prototype, getter, ItemNull, key, ItemNull);
    struct Getter { const char* name; DomRealmFn0 function; } getters[] = {
        {"root", dom_node_iterator_get_root}, {"referenceNode", dom_node_iterator_get_reference},
        {"pointerBeforeReferenceNode", dom_node_iterator_get_before},
        {"whatToShow", dom_node_iterator_get_mask}, {"filter", dom_node_iterator_get_filter}
    };
    for (const auto& entry : getters) {
        getter.set(dom_realm_new_function(entry.function));
        key.set(js_string_key(entry.name));
        dom_realm_install_accessor(held.get(), key.get(), getter.get(), ItemNull, 0);
    }
    dom_realm_install_method(held.get(), "nextNode", dom_node_iterator_next);
    dom_realm_install_method(held.get(), "previousNode", dom_node_iterator_previous);
    dom_realm_install_method(held.get(), "detach", dom_node_iterator_detach);
}

static Item dom_document_create_node_iterator(Item root_item, Item mask_item, Item filter_item) {
    Item receiver = dom_realm_receiver();
    DomNode* document_node = (DomNode*)dom_unwrap_element(receiver);
    if ((!document_node || document_node->node_type != DOM_NODE_DOCUMENT) &&
            !js_document_proxy_doc_from_item(receiver))
        return dom_realm_throw_type_error("Illegal Document receiver");
    if (!dom_unwrap_element(root_item)) return dom_realm_throw_type_error("NodeIterator root must be a Node");
    if (!js_root_vector_ensure_registered(&js_runtime_state.dom)) return ItemError;
    JS_ROOTS(roots, root, root_item, filter, filter_item, mask, mask_item,
        iterator, ItemNull, weak, ItemNull, state, ItemNull, registry, ItemNull);
    if (is_js_undefined(filter.get())) filter.set(ItemNull);
    uint32_t what = UINT32_MAX;
    if (!is_js_undefined(mask.get())) {
        mask.set(js_to_number(mask.get()));
        if (item_is_error(mask.get())) return mask.get();
        what = (uint32_t)js_to_int32(it2d(mask.get()));
    }
    if (filter.get().item != ITEM_NULL && !js_is_object_value(filter.get()))
        return dom_realm_throw_type_error("NodeFilter must be an object");
    iterator.set(dom_realm_new_object_of_class(JS_CLASS_NODE_ITERATOR));
    if (iterator.get().item == ITEM_NULL) return ItemError;
    state.set(js_new_object());
    dom_realm_set_name(state.get(), JS_TRAVERSAL_ROOT, root.get());
    dom_realm_set_name(state.get(), JS_TRAVERSAL_FILTER, filter.get());
    dom_realm_set_name(state.get(), JS_TRAVERSAL_ACTIVE, {.item = ITEM_FALSE});
    dom_realm_set_name(state.get(), JS_ITERATOR_MASK, {.item = i2it((int64_t)what)});
    dom_iterator_set_pointer(state.get(), JS_ITERATOR_REFERENCE, JS_ITERATOR_BEFORE, root.get(), true);
    dom_realm_set_name(state.get(), JS_ITERATOR_CANDIDATE, ItemNull);
    dom_bind_interface_prototype(dom_realm_global(), iterator.get(), "NodeIterator");
    if (get_type_id(js_runtime_state.dom.node_iterators) != LMD_TYPE_ARRAY) {
        registry.set(js_array_new(0));
        if (item_is_error(registry.get())) return registry.get();
        weak.set(js_weakmap_new());
        if (item_is_error(weak.get())) return weak.get();
        JS_RETURN_IF_ERROR(js_array_push(registry.get(), weak.get()));
        js_runtime_state.dom.node_iterators = registry.get();
    }
    // cursor slots stay in an ephemeron value, outside author-visible properties.
    JS_RETURN_IF_ERROR(js_collection_method(js_runtime_state.dom.node_iterators.array->items[0],
        0, iterator.get(), state.get()));
    weak.set(js_weakref_new(iterator.get()));
    if (item_is_error(weak.get())) return weak.get();
    Item pushed = js_array_push(js_runtime_state.dom.node_iterators, weak.get());
    return item_is_error(pushed) ? pushed : iterator.get();
}

extern "C" void dom_document_install_traversal_interface(Item prototype) {
    dom_realm_install_method(prototype, "createNodeIterator", dom_document_create_node_iterator);
}

extern "C" Item dom_document_create_event_bridge(Item interface_name) {
    const char* interface_text = fn_to_cstr(interface_name);
    if (!interface_text) interface_text = "";
    if (strcmp(interface_text, "CustomEvent") == 0) {
        return js_create_custom_event_init("", false, false, false, ItemNull);
    }
    if (strcmp(interface_text, "StorageEvent") == 0) {
        return js_ctor_storage_event_fn(js_name_item(""), make_js_undefined());
    }
    if (strcmp(interface_text, "TextEvent") == 0) {
        return js_create_text_event_init("", false, false, false, ItemNull, "");
    }
    if (strcmp(interface_text, "TimeEvent") == 0) return js_create_time_event_init("", 0, ItemNull);
    return js_create_event_init("", false, false, false);
}

static bool dom_append_document_text(DomDocument* doc, StrView text) {
    DomNode* cursor = doc->js.write_cursor;
    DomElement* parent = cursor && cursor->parent ? cursor->parent->as_element()
        : dom_document_body_element(doc);
    if (!parent) return false;
    DomElement* fragment = dom_parse_html_fragment(doc, text, parent, DomFragmentScriptMode::parser_inserted);
    if (!fragment) return false;
    RootFrame roots(4);
    Rooted<Item> fragment_root(roots, dom_wrap_element(fragment));
    Rooted<Item> reference(roots, cursor && cursor->next_sibling
        ? dom_wrap_element(cursor->next_sibling) : ItemNull);
    Rooted<Item> child(roots, ItemNull);
    Rooted<Item> inserted(roots, ItemNull);
    while (fragment->first_child) {
        child.set(dom_wrap_element(fragment->first_child));
        inserted.set(dom_insert_before_bridge(parent, child.get(), reference.get()));
        DomNode* node = (DomNode*)dom_unwrap_element(inserted.get());
        if (!node || item_is_error(inserted.get())) return false;
        // parser-written scripts run at the insertion point before the writing script resumes.
        doc->js.write_cursor = node;
        if (node->is_element() && doc->js.write_script_subtree) {
            doc->js.write_script_subtree(doc->js.write_script_context, node->as_element());
        }
    }
    return true;
}


// ============================================================================
// Document Property Access
// ============================================================================

extern "C" Item dom_document_fonts_bridge(void) {
    if (!dom_ensure_roots()) return ItemNull;
    if (get_type_id(js_document_fonts_value) != LMD_TYPE_MAP) {
        // Root-range cleanup clears expired realm cache slots to zero; rebuild
        // the FontFaceSet instead of publishing that non-object as `fonts`.
        js_document_fonts_value = js_create_document_fonts_object();
    }
    return js_document_fonts_value;
}
JS_FORWARD_ITEM(dom_document_stylesheets_bridge, (void), dom_cssom_get_document_stylesheets, ())

extern "C" Item dom_document_default_view_bridge(void* doc_ptr) {
    DomDocument* doc = (DomDocument*)doc_ptr;
    if (!dom_doc_has_browsing_context(doc)) {
        return ItemNull;
    }
    if (doc && doc != _js_main_document) {
        Item w = lookup_foreign_doc_wrapper(doc);
        return w.item ? w : ItemNull;
    }
    if (js_document_default_view.item != ITEM_NULL) {
        return js_document_default_view;
    }
    return ItemNull;
}
JS_FORWARD_ITEM(dom_document_implementation_bridge, (void), dom_get_implementation, ())
static Item dom_document_design_mode_value(DomDocument* document) {
    return js_name_item(document && document->design_mode ? "on" : "off");
}

// The behavior package determines designMode compatibility semantics. This
// bridge writes its canonical Boolean to the active document without selecting
// a host, focus target, or editing action (D10.2.1).
extern "C" Item dom_document_set_design_mode_bridge(Item enabled_item) {
    DomDocument* document = _js_current_document
        ? _js_current_document : _js_main_document;
    if (!document || get_type_id(enabled_item) != LMD_TYPE_BOOL) {
        return (Item){.item = ITEM_FALSE};
    }
    bool enabled = it2b(enabled_item);
    document->design_mode = enabled;
    js_document_design_mode = enabled;
    return (Item){.item = ITEM_TRUE};
}

JS_FORWARD_EXPRESSION(Item, dom_document_design_mode_bridge, (void),
    (dom_document_design_mode_value(_js_current_document
        ? _js_current_document : _js_main_document)))

static DomElement* dom_active_focus_target(DomDocument* doc) {
    if (DomElement* focused = dom_document_focused_target(doc)) return focused;
    DocState* state = doc ? doc->state : dom_current_state();
    DomElement* active_element = tc_get_active_element(state);
    if (active_element && active_element->doc == doc && dom_node_is_connected(active_element))
        return active_element;
    return nullptr;
}

extern "C" Item dom_document_active_element_bridge(void* doc_ptr) {
    DomDocument* doc = (DomDocument*)doc_ptr;
    DomElement* root = doc ? doc->root : nullptr;
    if (DomElement* focused = dom_active_focus_target(doc)) {
        // Document scope exposes the outer shadow host for a focused descendant.
        return dom_wrap_element(dom_retarget_node(focused, dom_shadow_root(focused), nullptr));
    }
    DomElement* body = dom_document_body_element(doc);
    if (body) return dom_wrap_element(body);
    return root ? dom_wrap_element(root) : ItemNull;
}

// Location and history read the owning document's native URL record.
// One accessor row instead of a repeated strcmp chain per surface.
typedef const char* (*JsUrlComponentGet)(const Url*);
typedef struct JsUrlComponent {
    const char* name;
    JsUrlComponentGet get;
} JsUrlComponent;

static const JsUrlComponent k_url_components[] = {
    { "href",     url_get_href },
    { "protocol", url_get_protocol },
    { "hostname", url_get_hostname },
    { "port",     url_get_port },
    { "pathname", url_get_pathname },
    { "search",   url_get_search },
    { "hash",     url_get_hash },
    { "host",     url_get_host },
    { "origin",   url_get_origin },
};

size_t dom_location_component_count(void) {
    return sizeof(k_url_components) / sizeof(k_url_components[0]);
}

const char* dom_location_component_name(size_t index) {
    return index < dom_location_component_count() ? k_url_components[index].name : nullptr;
}

Item dom_location_set_component(Item document, size_t index, Item value) {
    DomDocument* doc = js_document_proxy_doc_from_item(document);
    if (!doc || index >= dom_location_component_count()) return ItemError;
    // keep existing navigation semantics while binding captured setters to their owning document.
    void* previous = dom_swap_active_document(doc);
    Item result = dom_document_proxy_set_property(js_name_item(k_url_components[index].name), value);
    dom_restore_active_document(previous);
    return result;
}

static Item dom_url_component_value(const Url* url, JsUrlComponentGet get) {
    const char* value = url ? get(url) : nullptr;
    return js_name_item(value ? value : "");
}

static bool js_url_component_item(const Url* url, const char* prop, Item* out) {
    if (!prop || !out) return false;
    for (size_t i = 0; i < sizeof(k_url_components) / sizeof(k_url_components[0]); i++) {
        if (strcmp(k_url_components[i].name, prop) != 0) continue;
        *out = dom_url_component_value(url, k_url_components[i].get);
        return true;
    }
    return false;
}

extern "C" Item dom_core_location_hash(Item n) {
    // lambda views read their own document's live history URL without a JS Location object.
    const DomDocument* doc = static_cast<DomDocument*>(dom_document_from_item(n));
    return doc ? dom_url_component_value(doc->url, url_get_hash) : ItemNull;
}

Item dom_location_get_component(Item document, size_t index) {
    DomDocument* doc = js_document_proxy_doc_from_item(document);
    if (!doc || index >= dom_location_component_count()) return ItemError;
    return dom_url_component_value(doc->url, k_url_components[index].get);
}

static bool dom_form_named_getter_reserved_name(const char* prop);
// ----------------------------------------------------------------------
// DOM property identity
//
// The property-dispatch functions used to test a name with a chain of up to
// 138 strcmp calls. This table names every dispatched property once and
// resolves a name to an id with a single binary search; the chains become
// switches over the id.
//
// Rows are in ASCII order of the property name, which strcmp-based bsearch
// relies on; a compile-time check below enforces this for every build.
// ----------------------------------------------------------------------
#define JS_DOM_PROPS(X) \
    X(RANGE,                     "Range") \
    X(SELECTION,                 "Selection") \
    X(URL,                       "URL") \
    X(__PROTO__,                 "__proto__") \
    X(ACCEPT,                    "accept") \
    X(ACCEPT_CHARSET,            "acceptCharset") \
    X(ACTION,                    "action") \
    X(ACTIVE_ELEMENT,            "activeElement") \
    X(ATTRIBUTES,                "attributes") \
    X(AUTOCAPITALIZE,            "autocapitalize") \
    X(AUTOCOMPLETE,              "autocomplete") \
    X(AUTOCORRECT,               "autocorrect") \
    X(AUTOFOCUS,                 "autofocus") \
    X(BODY,                      "body") \
    X(CELLS,                     "cells") \
    X(CHARACTER_SET,             "characterSet") \
    X(CHARSET,                   "charset") \
    X(CHECKED,                   "checked") \
    X(CHILD_ELEMENT_COUNT,       "childElementCount") \
    X(CHILD_NODES,               "childNodes") \
    X(CHILDREN,                  "children") \
    X(CLASS_LIST,                "classList") \
    X(CLASS_NAME,                "className") \
    X(CLIENT_HEIGHT,             "clientHeight") \
    X(CLIENT_LEFT,               "clientLeft") \
    X(CLIENT_TOP,                "clientTop") \
    X(CLIENT_WIDTH,              "clientWidth") \
    X(COLS,                      "cols") \
    X(COMPAT_MODE,               "compatMode") \
    X(CONTENT,                   "content") \
    X(CONTENT_DOCUMENT,          "contentDocument") \
    X(CONTENT_EDITABLE,          "contentEditable") \
    X(CONTENT_TYPE,              "contentType") \
    X(CONTENT_WINDOW,            "contentWindow") \
    X(CURRENT_SCRIPT,            "currentScript") \
    X(DATA,                      "data") \
    X(DATASET,                   "dataset") \
    X(DEFAULT_CHECKED,           "defaultChecked") \
    X(DEFAULT_SELECTED,          "defaultSelected") \
    X(DEFAULT_VALUE,             "defaultValue") \
    X(DEFAULT_VIEW,              "defaultView") \
    X(DESIGN_MODE,               "designMode") \
    X(DISABLED,                  "disabled") \
    X(DOCTYPE,                   "doctype") \
    X(DOCUMENT,                  "document") \
    X(DOCUMENT_ELEMENT,          "documentElement") \
    X(ELEMENTS,                  "elements") \
    X(ENCODING,                  "encoding") \
    X(ENCTYPE,                   "enctype") \
    X(ENTER_KEY_HINT,            "enterKeyHint") \
    X(FIRST_CHILD,               "firstChild") \
    X(FIRST_ELEMENT_CHILD,       "firstElementChild") \
    X(FONTS,                     "fonts") \
    X(FORM,                      "form") \
    X(FORM_ACTION,               "formAction") \
    X(FORM_ENCTYPE,              "formEnctype") \
    X(FORM_METHOD,               "formMethod") \
    X(FORM_NO_VALIDATE,          "formNoValidate") \
    X(FORM_TARGET,               "formTarget") \
    X(FORMS,                     "forms") \
    X(HASH,                      "hash") \
    X(HEAD,                      "head") \
    X(HEIGHT,                    "height") \
    X(HREF,                      "href") \
    X(HTML_FOR,                  "htmlFor") \
    X(ID,                        "id") \
    X(IMPLEMENTATION,            "implementation") \
    X(INDETERMINATE,             "indeterminate") \
    X(INDEX,                     "index") \
    X(INNER_HTML,                "innerHTML") \
    X(INNER_TEXT,                "innerText") \
    X(INPUT_MODE,                "inputMode") \
    X(IS_CONNECTED,              "isConnected") \
    X(IS_CONTENT_EDITABLE,       "isContentEditable") \
    X(LABEL,                     "label") \
    X(LAST_CHILD,                "lastChild") \
    X(LAST_ELEMENT_CHILD,        "lastElementChild") \
    X(LENGTH,                    "length") \
    X(LINKS,                     "links") \
    X(LOCAL_NAME,                "localName") \
    X(LOCATION,                  "location") \
    X(MAX,                       "max") \
    X(MAX_LENGTH,                "maxLength") \
    X(METHOD,                    "method") \
    X(MIN,                       "min") \
    X(MIN_LENGTH,                "minLength") \
    X(MULTIPLE,                  "multiple") \
    X(NAME,                      "name") \
    X(NAMESPACE_URI,             "namespaceURI") \
    X(NATURAL_HEIGHT,            "naturalHeight") \
    X(NATURAL_WIDTH,             "naturalWidth") \
    X(NEXT_ELEMENT_SIBLING,      "nextElementSibling") \
    X(NEXT_SIBLING,              "nextSibling") \
    X(NO_VALIDATE,               "noValidate") \
    X(NODE_NAME,                 "nodeName") \
    X(NODE_TYPE,                 "nodeType") \
    X(NODE_VALUE,                "nodeValue") \
    X(OFFSET_HEIGHT,             "offsetHeight") \
    X(OFFSET_LEFT,               "offsetLeft") \
    X(OFFSET_PARENT,             "offsetParent") \
    X(OFFSET_TOP,                "offsetTop") \
    X(OFFSET_WIDTH,              "offsetWidth") \
    X(OPEN,                      "open") \
    X(OPTIONS,                   "options") \
    X(OUTER_HTML,                "outerHTML") \
    X(OWNER_DOCUMENT,            "ownerDocument") \
    X(OWNER_SVGELEMENT,          "ownerSVGElement") \
    X(PARENT_ELEMENT,            "parentElement") \
    X(PARENT_NODE,               "parentNode") \
    X(PART,                      "part") \
    X(PATTERN,                   "pattern") \
    X(PLACEHOLDER,               "placeholder") \
    X(PREFIX,                    "prefix") \
    X(PREVIOUS_ELEMENT_SIBLING,  "previousElementSibling") \
    X(PREVIOUS_SIBLING,          "previousSibling") \
    X(READ_ONLY,                 "readOnly") \
    X(READONLY,                  "readonly") \
    X(READY_STATE,               "readyState") \
    X(REFERRER,                  "referrer") \
    X(REL_LIST,                  "relList") \
    X(REQUIRED,                  "required") \
    X(ROWS,                      "rows") \
    X(SCRIPTS,                   "scripts") \
    X(SCROLL_HEIGHT,             "scrollHeight") \
    X(SCROLL_LEFT,               "scrollLeft") \
    X(SCROLL_TOP,                "scrollTop") \
    X(SCROLL_WIDTH,              "scrollWidth") \
    X(SCROLLING_ELEMENT,         "scrollingElement") \
    X(SELECT,                    "select") \
    X(SELECTED,                  "selected") \
    X(SELECTED_INDEX,            "selectedIndex") \
    X(SELECTED_OPTIONS,          "selectedOptions") \
    X(SELECTION_DIRECTION,       "selectionDirection") \
    X(SELECTION_END,             "selectionEnd") \
    X(SELECTION_START,           "selectionStart") \
    X(SET_RANGE_TEXT,            "setRangeText") \
    X(SET_SELECTION_RANGE,       "setSelectionRange") \
    X(SHEET,                     "sheet") \
    X(SIZE,                      "size") \
    X(SLOT,                      "slot") \
    X(SPELLCHECK,                "spellcheck") \
    X(SRC,                       "src") \
    X(SRCDOC,                    "srcdoc") \
    X(STEP,                      "step") \
    X(STYLE,                     "style") \
    X(STYLE_SHEETS,              "styleSheets") \
    X(T_BODIES,                  "tBodies") \
    X(T_FOOT,                    "tFoot") \
    X(T_HEAD,                    "tHead") \
    X(TAB_INDEX,                 "tabIndex") \
    X(TAG_NAME,                  "tagName") \
    X(TARGET,                    "target") \
    X(TEXT,                      "text") \
    X(TEXT_CONTENT,              "textContent") \
    X(TEXT_LENGTH,               "textLength") \
    X(TITLE,                     "title") \
    X(TRANSFORM,                 "transform") \
    X(TYPE,                      "type") \
    X(VALIDATION_MESSAGE,        "validationMessage") \
    X(VALIDITY,                  "validity") \
    X(VALUE,                     "value") \
    X(WIDTH,                     "width") \
    X(WILL_VALIDATE,             "willValidate") \
    X(WRAP,                      "wrap") \
    X(WRITING_SUGGESTIONS,       "writingSuggestions")

typedef enum JsDomPropId {
    JS_DOM_PROP_NONE = 0,
#define JS_DOM_PROP_ENUM(name, text) JS_DOM_PROP_##name,
    JS_DOM_PROPS(JS_DOM_PROP_ENUM)
#undef JS_DOM_PROP_ENUM
    JS_DOM_PROP_COUNT
} JsDomPropId;

typedef struct JsDomPropRow {
    const char* name;
    JsDomPropId id;
} JsDomPropRow;

static constexpr JsDomPropRow k_dom_props[] = {
#define JS_DOM_PROP_ROW(name, text) { text, JS_DOM_PROP_##name },
    JS_DOM_PROPS(JS_DOM_PROP_ROW)
#undef JS_DOM_PROP_ROW
};

// binary search requires every property name to be unique and ordered.
static constexpr bool dom_prop_rows_are_sorted() {
    for (size_t i = 1; i < sizeof(k_dom_props) / sizeof(k_dom_props[0]); i++) {
        const char* left = k_dom_props[i - 1].name;
        const char* right = k_dom_props[i].name;
        while (*left && *left == *right) { left++; right++; }
        if ((unsigned char)*left >= (unsigned char)*right) return false;
    }
    return true;
}
static_assert(dom_prop_rows_are_sorted(), "DOM property names must be in ASCII order");

static int dom_prop_row_compare(const void* key, const void* row) {
    return strcmp((const char*)key, ((const JsDomPropRow*)row)->name);
}

// JS_DOM_PROP_NONE for any name the dispatchers do not special-case.
static JsDomPropId dom_prop_id(const char* prop) {
    if (!prop) return JS_DOM_PROP_NONE;
    const JsDomPropRow* row = (const JsDomPropRow*)bsearch(prop, k_dom_props,
        sizeof(k_dom_props) / sizeof(k_dom_props[0]), sizeof(k_dom_props[0]),
        dom_prop_row_compare);
    return row ? row->id : JS_DOM_PROP_NONE;
}

static bool dom_property_reads_box_geometry(JsDomPropId property) {
    switch (property) {
        case JS_DOM_PROP_OFFSET_PARENT:
        case JS_DOM_PROP_OFFSET_WIDTH: case JS_DOM_PROP_OFFSET_HEIGHT:
        case JS_DOM_PROP_OFFSET_TOP: case JS_DOM_PROP_OFFSET_LEFT:
        case JS_DOM_PROP_CLIENT_WIDTH: case JS_DOM_PROP_CLIENT_HEIGHT:
        case JS_DOM_PROP_CLIENT_TOP: case JS_DOM_PROP_CLIENT_LEFT:
        case JS_DOM_PROP_SCROLL_WIDTH: case JS_DOM_PROP_SCROLL_HEIGHT:
        case JS_DOM_PROP_SCROLL_TOP: case JS_DOM_PROP_SCROLL_LEFT:
            return true;
        default:
            return false;
    }
}

extern "C" bool dom_property_reads_box_geometry(const char* name) {
    return dom_property_reads_box_geometry(dom_prop_id(name));
}


// The document's own properties, resolved against a named document rather than
// a global "current document". ESO93 made the document reachable as a node;
// this makes that node able to answer as a Document too (ESO101), which needs
// the query to say *which* document -- a Lambda-only document never sets the
// global, and a node knows its own.
static Item dom_document_base_uri(DomDocument* doc) {
    Url* resolved = dom_document_resolve_url(doc);
    Item result = js_name_item(resolved ? url_get_href(resolved) : "about:blank");
    if (resolved) url_destroy(resolved);
    return result;
}

static Item dom_document_get_property_for(DomDocument* doc_arg, Item prop_name) {
    if (!doc_arg) {
        log_debug("dom_document_get_property: no document");
        return ItemNull;
    }

    const char* prop = fn_to_cstr(prop_name);
    JsDomPropId prop_id = dom_prop_id(prop);
    if (!prop) return ItemNull;

    DomDocument* doc = doc_arg;
    DomElement* root = doc->root;  // may be NULL for foreign docs created via createDocument

    if (strcmp(prop, "baseURI") == 0) return dom_document_base_uri(doc);

    // documentElement — the root <html> element
    if (prop_id == JS_DOM_PROP_DOCUMENT_ELEMENT) {
        return root ? dom_wrap_element(root) : ItemNull;
    }

    // CSSOM View: a standards-mode HTML document scrolls through its root.
    if (prop_id == JS_DOM_PROP_SCROLLING_ELEMENT) {
        return root ? dom_wrap_element(root) : ItemNull;
    }

    // Document implements ParentNode too.  Bootstrap loaders commonly append
    // deferred scripts through document.lastElementChild (the html element).
    if (prop_id == JS_DOM_PROP_FIRST_ELEMENT_CHILD ||
            prop_id == JS_DOM_PROP_LAST_ELEMENT_CHILD) {
        return root ? dom_wrap_element(root) : ItemNull;
    }
    if (prop_id == JS_DOM_PROP_CHILD_ELEMENT_COUNT) {
        return (Item){.item = i2it(root ? 1 : 0)};
    }

    // body — the <body> element
    if (prop_id == JS_DOM_PROP_BODY) {
        DomNode* child = root ? root->first_child : nullptr;
        while (child) {
            if (child->is_element()) {
                DomElement* elem = child->as_element();
                if (elem->tag_name() && str_icmp_cstr(elem->tag_name(), "body") == 0) {
                    return dom_wrap_element(elem);
                }
            }
            child = child->next_sibling;
        }
        return ItemNull;
    }

    // head — the <head> element
    if (prop_id == JS_DOM_PROP_HEAD) {
        DomNode* child = root ? root->first_child : nullptr;
        while (child) {
            if (child->is_element()) {
                DomElement* elem = child->as_element();
                if (elem->tag_name() && str_icmp_cstr(elem->tag_name(), "head") == 0) {
                    return dom_wrap_element(elem);
                }
            }
            child = child->next_sibling;
        }
        return ItemNull;
    }

    // HTML title text is stripped and collapsed; the underlying node retains authored whitespace.
    if (prop_id == JS_DOM_PROP_TITLE) {
        DomElement* title = dom_document_title_element(doc, false);
        if (!title) return js_name_item("");
        StrBuf* text = strbuf_new_cap(64);
        dom_collect_text_content(title, text);
        if (text->str) text->length = str_collapse_ascii_whitespace(
            text->str, text->capacity, text->str, text->length, true);
        String* result = heap_create_name(text->str ? text->str : "");
        strbuf_free(text);
        return (Item){.item = s2it(result)};
    }

    // v12: URL — full document URL as string
    if (prop_id == JS_DOM_PROP_URL) {
        Url* url = doc->url;
        if (url) {
            const char* href = url_get_href(url);
            if (href) return js_name_item(href);
        }
        return js_name_item("");
    }

    if (prop_id == JS_DOM_PROP_LOCATION) {
        return dom_doc_has_browsing_context(doc)
            ? dom_location_for_document(doc_to_proxy_item(doc)) : ItemNull;
    }
    if (prop_id == JS_DOM_PROP_DOCUMENT) {
        return doc_to_proxy_item(doc);
    }
    // readyState — legacy defaults to "complete"; the Phase 4 post-DOM
    // script scheduler updates this during modeled lifecycle transitions.
    if (prop_id == JS_DOM_PROP_READY_STATE) {
        const char* ready_state = doc->js.ready_state ? doc->js.ready_state : "complete";
        return js_name_item(ready_state);
    }

    if (prop_id == JS_DOM_PROP_FONTS) {
        return dom_document_fonts_bridge();
    }

    // compatMode
    if (prop_id == JS_DOM_PROP_COMPAT_MODE) {
        return js_name_item("CSS1Compat");
    }

    // Direct document loads have no initiating page. The Web API exposes that
    // state as an empty string so scripts can safely use string methods.
    if (prop_id == JS_DOM_PROP_REFERRER) {
        return js_name_item("");
    }

    // Document.cookie is scoped to this browsing context's session state.
    if (strcmp(prop, "cookie") == 0) {
        return dom_document_cookie_value(doc);
    }

    if (strcmp(prop, "domain") == 0) {
        const char* domain = doc->document_domain ? doc->document_domain
            : url_get_hostname(doc->url);
        return js_name_item(domain ? domain : "");
    }

    // F-1: document.forms — array of all <form> elements in the document.
    if (prop_id == JS_DOM_PROP_FORMS) {
        DomDocument* doc = doc_arg;
        return dom_live_document_forms_bridge((void*)doc);
    }

    if (prop_id == JS_DOM_PROP_LINKS) {
        return dom_live_document_links_bridge(doc_arg);
    }

    // HTMLDocument.scripts is a live HTMLCollection in document order.
    if (prop_id == JS_DOM_PROP_SCRIPTS) {
        return dom_live_document_get_elements_by_tag_name_bridge(doc,
            js_name_item("script", 6));
    }

    // HTML exposes the presently executing classic script only while its
    // source runs. Module and event-handler execution intentionally return null.
    if (prop_id == JS_DOM_PROP_CURRENT_SCRIPT) {
        return doc->js.current_script ? dom_wrap_element(doc->js.current_script) : ItemNull;
    }

    // characterSet / charset
    if (prop_id == JS_DOM_PROP_CHARACTER_SET || prop_id == JS_DOM_PROP_CHARSET) {
        return js_name_item("UTF-8");
    }

    // contentType
    if (prop_id == JS_DOM_PROP_CONTENT_TYPE) {
        return js_name_item("text/html");
    }

    // nodeType — DOCUMENT_NODE = 9
    if (prop_id == JS_DOM_PROP_NODE_TYPE) {
        return (Item){.item = i2it(9)};
    }

    // childNodes uses the same direct native VArray backend as element nodes;
    // the document stub supplies synthesized doctype + documentElement order.
    if (prop_id == JS_DOM_PROP_CHILD_NODES) {
        DomDocument* doc = doc_arg;
        if (!doc) return ItemNull;
        void* stub_v = dom_get_or_create_doc_node(doc);
        return stub_v ? dom_live_child_collection_bridge(stub_v, false) : ItemNull;
    }

    // nodeName
    if (prop_id == JS_DOM_PROP_NODE_NAME) {
        return js_name_item("#document");
    }

    // A Document is the root of its tree and belongs to no other: both of these
    // are null, not absent (DOM 4.4). Answering `undefined` made
    // `document.parentNode` read as a missing property rather than as the
    // spec's null (ESO101).
    if (prop_id == JS_DOM_PROP_PARENT_NODE ||
            prop_id == JS_DOM_PROP_PARENT_ELEMENT ||
            prop_id == JS_DOM_PROP_OWNER_DOCUMENT ||
            prop_id == JS_DOM_PROP_NODE_VALUE ||
            prop_id == JS_DOM_PROP_TEXT_CONTENT) {
        return ItemNull;
    }

    // styleSheets — collection of parsed CSSStyleSheet objects
    if (prop_id == JS_DOM_PROP_STYLE_SHEETS) {
        return dom_document_stylesheets_bridge();
    }

    // ownerDocument — the document itself has no owner (returns null)
    if (prop_id == JS_DOM_PROP_OWNER_DOCUMENT) {
        return ItemNull;
    }

    // defaultView — returns window (the global object)
    // Sizzle accesses document.defaultView for getComputedStyle.
    // Foreign documents (created via document.implementation.create*Document)
    // never have a browsing context, so defaultView must be null per HTML spec.
    if (prop_id == JS_DOM_PROP_DEFAULT_VIEW) {
        return dom_document_default_view_bridge((void*)doc_arg);
    }

    // For iframe content docs, expose Window-like properties on the same
    // wrapper so that contentWindow.X works (since contentWindow ===
    // contentDocument here). Also handle on the main doc proxy so existing
    // window-style access through `document` continues to function.
    if (doc_arg != _js_main_document &&
        dom_doc_has_browsing_context(doc_arg)) {
        if (prop_id == JS_DOM_PROP_DOCUMENT) {
            Item w = lookup_foreign_doc_wrapper(doc_arg);
            return w.item ? w : ItemNull;
        }
        if (prop_id == JS_DOM_PROP_SELECTION || prop_id == JS_DOM_PROP_RANGE) {
            Item global_ctor = js_get_global_property(prop_name);
            if (get_type_id(global_ctor) == LMD_TYPE_FUNC) return global_ctor;
            return ItemNull;
        }
    }

    // implementation — DOMImplementation (createHTMLDocument, createDocument, ...)
    if (prop_id == JS_DOM_PROP_IMPLEMENTATION) {
        return dom_document_implementation_bridge();
    }

    // doctype — DocumentType node (or null if document has none).
    // We synthesize a DOCTYPE node as the first child of the document stub
    // (see dom_get_or_create_doc_node). Expose it here so JS code that
    // does `document.doctype` (and Range/Selection APIs that take it as a
    // node argument) work.
    if (prop_id == JS_DOM_PROP_DOCTYPE) {
        DomDocument* doc = doc_arg;
        if (!doc) return ItemNull;
        void* stub = dom_get_or_create_doc_node(doc);
        if (!stub) return ItemNull;
        DomElement* e = (DomElement*)stub;
        DomNode* fc = e->first_child;
        if (!fc) return ItemNull;
        // synthesized doctype is the leading DomComment child
        if (fc->is_comment()) return dom_wrap_element(fc);
        return ItemNull;
    }

    DomDocument* expando_doc = doc_arg ? doc_arg : _js_main_document;
    void* stub_v = dom_get_or_create_doc_node(expando_doc);
    if (stub_v) {
        Item exp_map = expando_get_map((DomNode*)stub_v);
        if (exp_map.item != ITEM_NULL) {
            if (expando_map_has_key(exp_map, prop_name)) {
                return dom_realm_get(exp_map, prop_name);
            }
        }
    }

    // designMode is the legacy whole-document edit toggle. This first cut
    // exposes the IDL state; editing-host default actions still land in the
    // command engine phases.
    if (prop_id == JS_DOM_PROP_DESIGN_MODE) {
        return dom_document_design_mode_value(doc_arg);
    }

    // activeElement — currently focused element, or <body> as default per spec.
    if (prop_id == JS_DOM_PROP_ACTIVE_ELEMENT) {
        return dom_document_active_element_bridge((void*)doc);
    }

    expando_doc = doc_arg ? doc_arg : _js_main_document;
    stub_v = dom_get_or_create_doc_node(expando_doc);
    if (stub_v) {
        Item exp_map = expando_get_map((DomNode*)stub_v);
        if (exp_map.item != ITEM_NULL) {
            if (expando_map_has_key(exp_map, prop_name)) {
                return dom_realm_get(exp_map, prop_name);
            }
        }
    }

    if (doc_arg != _js_main_document &&
        dom_doc_has_browsing_context(doc_arg)) {
        Item global_value = js_get_global_property(prop_name);
        if (get_type_id(global_value) == LMD_TYPE_FUNC) {
            return global_value;
        }
    }

    log_debug("dom_document_get_property: unknown property '%s'", prop);
    return make_js_undefined();
}

// The global spelling: the browsing context's current document.
extern "C" Item dom_document_get_property(Item prop_name) {
    return dom_document_get_property_for(_js_current_document, prop_name);
}

// ============================================================================
// HTML form text-control selection model (§8 of Radiant_Design_Selection.md)
// ============================================================================
//
// `<input type=text|password|email|url|search|tel|number>` and `<textarea>`
// have their own "text control selection" (separate from the document's
// DomSelection). HTML §4.10.6 exposes:
//   .value (mutable)
//   .selectionStart / .selectionEnd (UTF-16 offsets)
//   .selectionDirection ("forward" / "backward" / "none")
//   .setSelectionRange(start, end [, direction])
//   .select()
//   .defaultValue
// The value allocation lives in `ViewState.data.form`; `FormControlProp`
// caches that buffer for native IDL and rendering access.
// `document.activeElement` and the "last focused text control" are tracked
// via the focus tracker in radiant/text_control.{hpp,cpp}; the helpers
// `tc_is_text_control`, `tc_get_or_create_form`, `tc_ensure_init`,
// `tc_set_value`, `tc_set_selection_range`, and the UTF-8↔UTF-16 conversions
// are all defined in radiant/text_control.cpp and re-used by event.cpp /
// render_form.cpp.

// Public entry — JS Selection.toString() consults this when the document
// selection is empty (or to override the empty result with the focused
// text control's selected substring per WPT stringifier_editable_element).
// Returns nullptr if no text control should contribute.
extern "C" String* dom_active_text_control_selected_text(void) {
    uint32_t blen = 0;
    const char* sel = tc_active_selected_text(dom_current_state(), &blen);
    if (!sel || !blen) return nullptr;
    return heap_strcpy((char*)sel, (int64_t)blen);
}

static uint8_t text_control_direction_from_item(Item value) {
    const char* d = fn_to_cstr(value);
    if (!d) return 0;
    if (strcmp(d, "forward") == 0) return 1;
    if (strcmp(d, "backward") == 0) return 2;
    return 0;
}

extern "C" Item dom_text_control_set_selection_range_bridge(void* dom_elem,
                                                               Item start_arg,
                                                               Item end_arg,
                                                               Item dir_arg);
extern "C" Item dom_text_control_select_bridge(void* dom_elem);
extern "C" Item dom_text_control_set_range_text_bridge(void* dom_elem,
                                                          Item replacement_arg,
                                                          Item start_arg,
                                                          Item end_arg,
                                                          Item mode_arg);

static bool dom_form_named_getter_reserved_name(const char* prop) {
    if (!prop) return true;
    return strcmp(prop, "elements") == 0 ||
        strcmp(prop, "length") == 0 ||
        strcmp(prop, "action") == 0 ||
        strcmp(prop, "method") == 0 ||
        strcmp(prop, "enctype") == 0 ||
        strcmp(prop, "encoding") == 0 ||
        strcmp(prop, "acceptCharset") == 0 ||
        strcmp(prop, "target") == 0 ||
        strcmp(prop, "noValidate") == 0 ||
        strcmp(prop, "autocomplete") == 0 ||
        strcmp(prop, "name") == 0 ||
        strcmp(prop, "submit") == 0 ||
        strcmp(prop, "reset") == 0 ||
        strcmp(prop, "checkValidity") == 0 ||
        strcmp(prop, "reportValidity") == 0 ||
        strcmp(prop, "requestSubmit") == 0;
}

static Item js_text_control_set_selection_range(Item start_arg, Item end_arg, Item dir_arg) {
    Item self = dom_realm_receiver();
    DomElement* elem = (DomElement*)dom_unwrap_element(self);
    return dom_text_control_set_selection_range_bridge((void*)elem, start_arg, end_arg, dir_arg);
}

extern "C" Item dom_text_control_set_selection_range_bridge(void* dom_elem,
                                                               Item start_arg,
                                                               Item end_arg,
                                                               Item dir_arg) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem || !tc_is_text_control_elem(elem)) return make_js_undefined();
    DocState* state = elem->doc ? elem->doc->state : dom_current_state();

    int64_t s = it2i(start_arg);
    int64_t e = it2i(end_arg);
    if (s < 0) s = 0;
    if (e < 0) e = 0;
    uint8_t dir = text_control_direction_from_item(dir_arg);
    form_control_set_selection(state, (View*)elem, (uint32_t)s, (uint32_t)e, dir);
    return make_js_undefined();
}

static Item js_text_control_select(void) {
    Item self = dom_realm_receiver();
    DomElement* elem = (DomElement*)dom_unwrap_element(self);
    return dom_text_control_select_bridge((void*)elem);
}

extern "C" Item dom_text_control_select_bridge(void* dom_elem) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem || !tc_is_text_control_elem(elem)) return make_js_undefined();

    tc_ensure_init(elem);
    FormControlProp* f = elem->form_storage();
    DocState* state = elem->doc ? elem->doc->state : dom_current_state();
    if (dom_is_script_focusable(elem)) {
        dom_engine_control_focus_programmatic(state, (View*)elem, false);
    }
    form_control_set_selection(state, (View*)elem, 0, f->current_value_u16_len, 0);
    return make_js_undefined();
}

static bool js_text_control_set_raw_value(DomElement* elem, const char* new_val,
                                          uint32_t new_len) {
    if (!elem || !tc_is_text_control_elem(elem)) return false;
    tc_ensure_init(elem);
    FormControlProp* f = tc_get_or_create_form(elem);
    if (!f) return false;

    DocState* state = elem->doc ? elem->doc->state : dom_current_state();
    if (!state && elem->doc) {
        state = dom_engine_document_ensure_state(elem->doc, "js_text_control_set_raw_value");
    }
    uint32_t new_u16_len = tc_utf8_to_utf16_length(new_val ? new_val : "", new_len);
    if (!dom_engine_control_store_text(state, (View*)elem, new_val,
                                       new_len, new_u16_len)) {
        return false;
    }
    if (f->selection_start > f->current_value_u16_len)
        f->selection_start = f->current_value_u16_len;
    if (f->selection_end > f->current_value_u16_len)
        f->selection_end = f->current_value_u16_len;
    if (f->selection_start > f->selection_end)
        f->selection_start = f->selection_end;
    f->tc_initialized = 1;

    f->state_ref = state;
    // A value write can clamp a focused control's selection; publish the
    // clamped range so the editing shadow remains synchronized before reflow.
    if (state) {
        state_store_set_text_control_selection(state, elem,
            f->selection_start, f->selection_end, f->selection_direction);
    } else {
        form_control_sync_text_control_state(state, (View*)elem);
    }
    form_control_sync_text_control_focus_state(state, (View*)elem);
    bool show_placeholder = f->current_value_len == 0 && f->placeholder && f->placeholder[0];
    state_set_bool(state, elem, STATE_PLACEHOLDER, show_placeholder);
    return true;
}

static Item js_text_control_set_range_text_for_elem(DomElement* elem,
                                                    Item replacement_arg,
                                                    Item start_arg,
                                                    Item end_arg,
                                                    Item mode_arg) {
    if (!elem || !tc_is_text_control_elem(elem)) return make_js_undefined();
    tc_ensure_init(elem);
    FormControlProp* f = elem->form_storage();
    if (!f) return make_js_undefined();

    Item replacement_item = js_to_string(replacement_arg);
    const char* replacement = fn_to_cstr(replacement_item);
    if (!replacement) replacement = "";
    uint32_t replacement_len = (uint32_t)strlen(replacement);
    uint32_t replacement_u16_len = tc_utf8_to_utf16_length(replacement, replacement_len);

    uint32_t old_value_u16_len = f->current_value_u16_len;
    uint32_t old_selection_start = f->selection_start;
    uint32_t old_selection_end = f->selection_end;
    uint8_t old_direction = f->selection_direction;

    uint32_t start = old_selection_start;
    uint32_t end = old_selection_end;
    if (!is_js_undefined(start_arg)) {
        int64_t start_i = dom_to_integer_or_zero(start_arg);
        start = start_i < 0 ? 0 : (uint32_t)start_i;
    }
    if (!is_js_undefined(end_arg)) {
        int64_t end_i = dom_to_integer_or_zero(end_arg);
        end = end_i < 0 ? 0 : (uint32_t)end_i;
    }
    if (start > end) {
        return dom_throw_index_size_error("The start offset is larger than the end offset.");
    }
    if (start > old_value_u16_len) start = old_value_u16_len;
    if (end > old_value_u16_len) end = old_value_u16_len;

    const char* old_value = f->current_value ? f->current_value : "";
    uint32_t start_u8 = tc_utf16_to_utf8_offset(old_value, f->current_value_len, start);
    uint32_t end_u8 = tc_utf16_to_utf8_offset(old_value, f->current_value_len, end);
    if (end_u8 < start_u8) end_u8 = start_u8;

    uint32_t prefix_len = start_u8;
    uint32_t suffix_len = f->current_value_len > end_u8 ? f->current_value_len - end_u8 : 0;
    uint32_t new_len = prefix_len + replacement_len + suffix_len;
    char* new_value = mem_join3(old_value, prefix_len, replacement, replacement_len,
                                old_value + end_u8, suffix_len, MEM_CAT_JS_RUNTIME);
    if (!new_value) return make_js_undefined();

    uint32_t final_start = old_selection_start;
    uint32_t final_end = old_selection_end;
    uint8_t final_direction = old_direction;
    const char* mode = is_js_undefined(mode_arg) ? "preserve" : fn_to_cstr(mode_arg);
    if (!mode) mode = "preserve";
    uint32_t inserted_end = start + replacement_u16_len;
    if (strcmp(mode, "select") == 0) {
        final_start = start;
        final_end = inserted_end;
        final_direction = 0;
    } else if (strcmp(mode, "start") == 0) {
        final_start = start;
        final_end = start;
        final_direction = 0;
    } else if (strcmp(mode, "end") == 0) {
        final_start = inserted_end;
        final_end = inserted_end;
        final_direction = 0;
    } else {
        int64_t delta = (int64_t)replacement_u16_len - (int64_t)(end - start);
        if (final_start > end) {
            final_start = (uint32_t)((int64_t)final_start + delta);
        } else if (final_start > start) {
            final_start = inserted_end;
        }
        if (final_end > end) {
            final_end = (uint32_t)((int64_t)final_end + delta);
        } else if (final_end > start) {
            final_end = inserted_end;
        }
    }

    if (!js_text_control_set_raw_value(elem, new_value, new_len)) {
        mem_free(new_value);
        return make_js_undefined();
    }
    mem_free(new_value);
    dom_expando_flag_set(elem, "__valueDirty", (Item){.item = b2it(true)});
    DocState* state = elem->doc ? elem->doc->state : dom_current_state();
    form_control_set_selection(state, (View*)elem,
        final_start, final_end, final_direction);
    return make_js_undefined();
}

static Item js_text_control_set_range_text(Item replacement_arg, Item start_arg,
                                           Item end_arg, Item mode_arg) {
    Item self = dom_realm_receiver();
    DomElement* elem = (DomElement*)dom_unwrap_element(self);
    return dom_text_control_set_range_text_bridge((void*)elem, replacement_arg,
        start_arg, end_arg, mode_arg);
}
JS_FORWARD_ITEM(dom_text_control_set_range_text_bridge, (void* dom_elem,                                                           Item replacement_arg,                                                           Item start_arg,                                                           Item end_arg,                                                           Item mode_arg), js_text_control_set_range_text_for_elem, ((DomElement*)dom_elem, replacement_arg, start_arg, end_arg, mode_arg))

static void dom_queue_scroll_into_view(DomElement* elem, bool center,
                                       bool if_needed = false,
                                       DomScrollAlign block_align = DOM_SCROLL_ALIGN_START,
                                       DomScrollAlign inline_align = DOM_SCROLL_ALIGN_NEAREST,
                                       DomScrollBehavior behavior = DOM_SCROLL_BEHAVIOR_AUTO) {
    DomDocument* doc = elem ? (elem->doc ? elem->doc : _js_current_document) : nullptr;
    dom_engine_queue_scroll_into_view(doc, elem, center, if_needed, block_align, inline_align, behavior);
}

static Item dom_focus_method(DomElement* elem, bool focus,
                                bool prevent_scroll) {
    if (!elem) return make_js_undefined();
    DocState* state = elem->doc ? elem->doc->state : dom_current_state();
    if (focus) {
        dom_ensure_geometry_snapshot(elem->doc);
        // The first geometry flush can create the document state; focus must
        // use that owner rather than the null state observed before layout.
        state = elem->doc ? elem->doc->state : dom_current_state();
        bool focusable = dom_is_script_focusable(elem);
        if (!focusable && dom_element_is_html_tag(elem, MARKUP_NAME_LABEL)) {
            // A label without its own focusable area delegates to its labeled control.
            elem = radiant_label_control(elem);
            focusable = !form_control_is_html_disabled(elem) && dom_is_script_focusable(elem);
        }
        if (focusable) {
            View* old_focus = state ? focus_get(state) : nullptr;
            js_document_active_element = elem;
            dom_engine_control_focus_programmatic(state, (View*)elem, false);
            // focus() on an already-focused editing host must preserve the
            // live selection; reinitialising it here moves scripted caret
            // placement back to the host start before the next key event.
            if (old_focus != (View*)elem) {
                dom_focus_set_selection_for_element(state, elem);
            }
            if (old_focus != (View*)elem) dom_dispatch_focus_events(elem);
            if (!prevent_scroll) dom_queue_scroll_into_view(elem, true);
        }
    } else {
        if (js_document_active_element == elem) js_document_active_element = nullptr;
        if (focus_get(state) == (View*)elem) focus_clear(state);
    }
    return make_js_undefined();
}

extern "C" Item dom_focus_method_bridge(void* dom_elem, bool focus) {
    return dom_focus_method((DomElement*)dom_elem, focus, false);
}

extern "C" bool dom_focus_editing_host_for_automation(void* dom_elem) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem || !dom_is_editing_host(elem) ||
        !dom_is_script_focusable(elem)) {
        return false;
    }
    DocState* state = elem->doc ? elem->doc->state : dom_current_state();
    if (!state) return false;
    // Template documents have no JS runtime, so returning a JS Item through
    // focus() would dereference an unbound interpreter context. The common
    // focus and Selection writers are sufficient for physical input routing.
    // Scriptless automation has no JsRuntimeState slot; DocState is the
    // authoritative focus owner until a JavaScript realm is bound.
    if (js_active_runtime_state) js_document_active_element = elem;
    View* old_focus = focus_get(state);
    dom_engine_control_focus_programmatic(state, (View*)elem, false);
    // automation focus follows the same idempotent focus contract as JS:
    // preserve an explicitly placed selection when the host already owns focus.
    if (old_focus != (View*)elem) {
        dom_focus_set_selection_for_element(state, elem);
    }
    return true;
}

extern "C" Item dom_click_method_bridge(Item elem_item) {
    DomElement* elem = (DomElement*)dom_unwrap_element(elem_item);
    if (!elem || form_control_is_html_disabled(elem)) return make_js_undefined();
    // D6.3.3: MouseEvent construction and dispatch can collect both JS carriers.
    RootFrame roots(2);
    Rooted<Item> element_root(roots, elem_item);
    Rooted<Item> event_root(roots, ItemNull);
    DomStyleRareExt* state = elem->ensure_rare_ext();
    if (!state) return ItemError;
    // HTML click() suppresses re-entry on this element through dispatch and activation.
    if (state->click_in_progress) return make_js_undefined();
    state->click_in_progress = true;
    event_root.set(js_create_click_mouse_event());
    // click() has a void return even when dispatch reports a canceled event.
    Item result = item_is_error(event_root.get()) ? event_root.get()
        : dom_dispatch_event(element_root.get(), event_root.get());
    state->click_in_progress = false;
    return item_is_error(result) ? result : make_js_undefined();
}

#define JS_DOM_EVENT_LISTENER_BRIDGE(name, operation) \
extern "C" Item name(Item target_item, Item type, Item callback, Item opts) { \
    operation(target_item, type, callback, opts); \
    return make_js_undefined(); \
}
extern "C" Item dom_add_event_listener_bridge(Item target_item, Item type,
        Item callback, Item opts) {
    Item result = dom_add_event_listener(target_item, type, callback, opts);
    return item_is_error(result) ? result : make_js_undefined();
}
JS_DOM_EVENT_LISTENER_BRIDGE(dom_remove_event_listener_bridge,
    dom_remove_event_listener)
#undef JS_DOM_EVENT_LISTENER_BRIDGE

// dispatch keeps the wrapped target identity shared with listener lookup.
JS_FORWARD_ITEM(dom_dispatch_event_bridge, (Item target_item, Item event_item),
    dom_dispatch_event, (target_item, event_item))

static Item dom_text_replace_data_method(DomText* text_node, Item offset_arg,
                                            Item count_arg, Item data_arg) {
    if (!text_node) return make_js_undefined();
    int64_t offset = dom_to_integer_or_zero(offset_arg);
    int64_t count = dom_to_integer_or_zero(count_arg);
    if (offset < 0 || count < 0) {
        return dom_throw_index_size_error("The offset or count is negative.");
    }

    JS_RETURN_IF_ERROR(dom_replace_text_data(text_node, (uint32_t)offset,
        (uint32_t)count, js_to_string(data_arg)));
    return make_js_undefined();
}
JS_FORWARD_STATIC_ITEM(dom_text_insert_data_method, (DomText* text_node, Item offset_arg,                                            Item data_arg), dom_text_replace_data_method, (text_node, offset_arg, (Item){.item = i2it(0)}, data_arg))

static Item dom_text_append_data_method(DomText* text_node, Item data_arg) {
    if (!text_node) return make_js_undefined();
    return dom_text_replace_data_method(text_node,
        (Item){.item = i2it((int64_t)dom_text_utf16_length(text_node))},
        (Item){.item = i2it(0)}, data_arg);
}
JS_FORWARD_STATIC_ITEM(dom_text_delete_data_method, (DomText* text_node, Item offset_arg,                                            Item count_arg), dom_text_replace_data_method, (text_node, offset_arg, count_arg, js_name_item("")))

static Item dom_text_substring_data_method(DomText* text_node, Item offset_arg,
                                              Item count_arg) {
    if (!text_node) return js_name_item("");
    int64_t offset = dom_to_integer_or_zero(offset_arg);
    int64_t count = dom_to_integer_or_zero(count_arg);
    if (offset < 0 || count < 0) {
        return dom_throw_index_size_error("The offset or count is negative.");
    }
    uint32_t old_u16_len = dom_text_utf16_length(text_node);
    if ((uint64_t)offset > old_u16_len) {
        return dom_throw_index_size_error("The offset is larger than the CharacterData length.");
    }
    uint32_t available = old_u16_len - (uint32_t)offset;
    uint32_t take = (uint64_t)count > available ? available : (uint32_t)count;
    uint32_t start_u8 = dom_text_utf16_to_utf8(text_node, (uint32_t)offset);
    uint32_t end_u8 = dom_text_utf16_to_utf8(text_node, (uint32_t)offset + take);
    if (end_u8 < start_u8) end_u8 = start_u8;
    const char* chars = text_node->text ? text_node->text : "";
    String* s = heap_strcpy((char*)chars + start_u8, end_u8 - start_u8);
    return (Item){.item = s2it(s)};
}

static Item dom_text_split_method(DomText* text_node, Item offset_arg) {
    if (!text_node) return make_js_undefined();
    int64_t offset = dom_to_integer_or_zero(offset_arg);
    if (offset < 0) {
        return dom_throw_index_size_error("The offset is negative.");
    }
    uint32_t length = dom_text_utf16_length(text_node);
    if ((uint64_t)offset > length) {
        return dom_throw_index_size_error("The offset is larger than the CharacterData length.");
    }

    DomNode* parent = text_node->parent;
    DocState* state = dom_state_for_nodes((DomNode*)text_node, parent);
    DomText* right = dom_engine_text_split_at(state, text_node, (uint32_t)offset);
    if (!right) {
        return dom_throw_index_size_error("The text node cannot be split.");
    }

    // dom_text_split_at updates live ranges and the sibling chain; publish the
    // corresponding JS mutation after the new sibling is fully linked.
    dom_record_mutation_detail(DOM_JS_MUTATION_CHILD_INSERT,
                                  (DomNode*)right, parent, 0);
    dom_mutation_notify(DOM_JS_MUTATION_CHILD_INSERT,
                           (DomNode*)right, parent);
    return dom_wrap_element((void*)right);
}

extern "C" Item dom_set_text_data_property(void* text_ptr, Item value) {
    DomText* text_node = (DomText*)text_ptr;
    if (!text_node) return value;
    // The specialized MIR member path must preserve CharacterData's DOMString
    // conversion just like the generic host-property path.
    uint32_t old_u16_len = dom_text_utf16_length(text_node);
    // the shared helper updates live ranges and publishes the text mutation.
    JS_RETURN_IF_ERROR(dom_replace_text_data(text_node, 0, old_u16_len, js_to_string(value)));
    return value;
}

#define JS_DOM_TEXT_BRIDGE_1(name, method) \
    extern "C" Item name(void* text_ptr, Item a) { \
        return method((DomText*)text_ptr, a); \
    }
#define JS_DOM_TEXT_BRIDGE_2(name, method) \
    extern "C" Item name(void* text_ptr, Item a, Item b) { \
        return method((DomText*)text_ptr, a, b); \
    }
#define JS_DOM_TEXT_BRIDGE_3(name, method) \
    extern "C" Item name(void* text_ptr, Item a, Item b, Item c) { \
        return method((DomText*)text_ptr, a, b, c); \
    }
JS_DOM_TEXT_BRIDGE_3(dom_text_replace_data_bridge, dom_text_replace_data_method)
JS_DOM_TEXT_BRIDGE_2(dom_text_insert_data_bridge, dom_text_insert_data_method)
JS_DOM_TEXT_BRIDGE_1(dom_text_append_data_bridge, dom_text_append_data_method)
JS_DOM_TEXT_BRIDGE_2(dom_text_delete_data_bridge, dom_text_delete_data_method)
JS_DOM_TEXT_BRIDGE_2(dom_text_substring_data_bridge, dom_text_substring_data_method)
#undef JS_DOM_TEXT_BRIDGE_3
#undef JS_DOM_TEXT_BRIDGE_2
#undef JS_DOM_TEXT_BRIDGE_1

enum JsTextDataOperation {
    JS_TEXT_DATA_REPLACE,
    JS_TEXT_DATA_INSERT,
    JS_TEXT_DATA_APPEND,
    JS_TEXT_DATA_DELETE,
    JS_TEXT_DATA_SUBSTRING,
    JS_TEXT_DATA_SPLIT,
};

static Item js_text_data_body(Item callee, Item this_value, Item* args,
                              int argc, uint64_t* result_home) {
    (void)this_value; (void)result_home;
    JsFunction* fn = (JsFunction*)callee.function;
    DomNode* node = (DomNode*)dom_unwrap_element(dom_realm_receiver());
    if (!node || !node->is_text() || !fn) return make_js_undefined();
    Item arg0 = argc > 0 ? args[0] : make_js_undefined();
    Item arg1 = argc > 1 ? args[1] : make_js_undefined();
    Item arg2 = argc > 2 ? args[2] : make_js_undefined();
    switch ((JsTextDataOperation)js_fn_native(fn)->target.bits) {
    case JS_TEXT_DATA_REPLACE:
        return dom_text_replace_data_method(node->as_text(), arg0, arg1, arg2);
    case JS_TEXT_DATA_INSERT:
        return dom_text_insert_data_method(node->as_text(), arg0, arg1);
    case JS_TEXT_DATA_APPEND:
        return dom_text_append_data_method(node->as_text(), arg0);
    case JS_TEXT_DATA_DELETE:
        return dom_text_delete_data_method(node->as_text(), arg0, arg1);
    case JS_TEXT_DATA_SUBSTRING:
        return dom_text_substring_data_method(node->as_text(), arg0, arg1);
    case JS_TEXT_DATA_SPLIT:
        return dom_text_split_method(node->as_text(), arg0);
    default:
        return ItemError;
    }
}

// ============================================================================
// F-4: Constraint Validation API helpers
// ============================================================================

// Returns true if this element is "barred from constraint validation":
//   - type=hidden for input (submit/button/image/reset are NOT barred per WPT)
//   - disabled
//   - output, object, fieldset, datalist (not submittable)
//   - readonly
//   - element has a datalist ancestor
static bool _elem_is_barred(DomElement* elem) {
    if (!elem || !elem->tag_name()) return true;
    const char* tag = elem->tag_name();
    if (str_icmp_cstr(tag, "output") == 0 || str_icmp_cstr(tag, "object") == 0 ||
        str_icmp_cstr(tag, "fieldset") == 0 || str_icmp_cstr(tag, "datalist") == 0) {
        return true;
    }
    // Constraint validation, selector matching, and focusability share the
    // StateStore disabled-fieldset rule so a dynamically inserted control
    // cannot disagree about whether the first-legend exemption applies.
    if (dom_engine_control_is_disabled(_state_for_element(elem),
                                 static_cast<View*>(elem))) return true;
    // barred if readonly
    if (elem->has_attribute("readonly")) return true;
    if (str_icmp_cstr(tag, "input") == 0) {
        const char* type = dom_input_type_lower(elem);
        // Per HTML spec, input types hidden, reset, button are barred
        // from constraint validation.
        if (strcmp(type, "hidden") == 0 || strcmp(type, "reset") == 0 ||
            strcmp(type, "button") == 0) {
            return true;
        }
    }
    if (str_icmp_cstr(tag, "button") == 0) {
        // <button type=reset|button> is barred. Default and submit are not.
        const char* btype = elem->get_attribute("type");
        if (btype && (str_icmp_cstr(btype, "reset") == 0 || str_icmp_cstr(btype, "button") == 0)) {
            return true;
        }
    }
    if (str_icmp_cstr(tag, "input") == 0 || str_icmp_cstr(tag, "button") == 0 ||
        str_icmp_cstr(tag, "select") == 0 || str_icmp_cstr(tag, "textarea") == 0) {
        // check for datalist ancestor
        DomNode* p = elem->parent;
        while (p) {
            if (p->is_element()) {
                DomElement* pe = p->as_element();
                if (pe->tag_name() && str_icmp_cstr(pe->tag_name(), "datalist") == 0) return true;
            }
            p = p->parent;
        }
        return false;
    }
    return true; // not a form-associated submittable element
}

// Get the current value of a form element as a C-string (UTF-8).
extern "C" const char* dom_form_control_current_value(DomElement* elem) {
    if (!elem || !elem->tag_name()) return "";
    const char* tag = elem->tag_name();
    if (str_icmp_cstr(tag, "input") == 0) {
        RadiantInputValueKind kind = (RadiantInputValueKind)dom_engine_input_value_kind(
            elem->get_attribute("type"));
        if (kind != RADIANT_INPUT_VALUE_TEXT &&
            kind != RADIANT_INPUT_VALUE_UNSUPPORTED) {
            const char* live = dom_engine_input_live_value(elem);
            if (live) return live;
            const char* fallback = elem->get_attribute("value");
            return fallback ? fallback : "";
        }
        if (tc_is_text_control(elem)) {
            tc_ensure_init(elem);
            if (elem->form_storage() && elem->form_storage()->current_value) return elem->form_storage()->current_value;
            const char* fallback = elem->get_attribute("value");
            return fallback ? fallback : "";
        }
        const char* v = elem->get_attribute("value");
        return v ? v : "";
    }
    if (str_icmp_cstr(tag, "textarea") == 0) {
        tc_ensure_init(elem);
        return (elem->form_storage() && elem->form_storage()->current_value) ? elem->form_storage()->current_value : "";
    }
    return "";
}

static bool dom_element_value_is_empty(DomElement* element, const char* value) {
    if (value && value[0]) return false;
    if (!_is_tag(element, "textarea") || js_active_runtime_state) return true;
    StrBuf* content = strbuf_new_cap(32);
    if (!content) return true;
    dom_collect_text_content((DomNode*)element, content);
    bool empty = content->length == 0;
    strbuf_free(content);
    return empty;
}

extern "C" int dom_css_element_placeholder_shown(void* element_ptr) {
    DomElement* element = (DomElement*)element_ptr;
    if (!element || !tc_is_text_control(element)) return 0;
    const char* placeholder = element->get_attribute("placeholder");
    return placeholder && *placeholder &&
        dom_element_value_is_empty(element, dom_form_control_current_value(element));
}

extern "C" bool dom_css_element_matches_range(void* element_ptr,
                                                 bool out_of_range) {
    DomElement* element = (DomElement*)element_ptr;
    if (!_is_tag(element, "input") || _elem_is_barred(element)) return false;
    const char* type = dom_input_type_lower(element);
    RadiantInputValueKind kind = (RadiantInputValueKind)
        dom_engine_input_value_kind(type);
    if (!dom_input_kind_has_range(kind)) return false;
    const char* min_value = element->get_attribute("min");
    const char* max_value = element->get_attribute("max");
    double parsed_bound = 0.0;
    bool has_limit = kind == RADIANT_INPUT_VALUE_RANGE ||
        (min_value && dom_engine_input_value_as_number(type, min_value, &parsed_bound)) ||
        (max_value && dom_engine_input_value_as_number(type, max_value, &parsed_bound));
    if (!has_limit) return false;
    const char* value = dom_form_control_current_value(element);
    RadiantInputValidity validity = {};
    dom_engine_input_value_validate(type, value ? value : "",
        min_value, max_value, element->get_attribute("step"), &validity);
    bool outside = validity.range_underflow || validity.range_overflow;
    return out_of_range ? outside : !outside;
}

// For a <select required> element, returns true iff no <option> is
// "selected" with a non-empty value (i.e. the placeholder option requires
// user to explicitly pick a non-empty one).
static bool _get_selectedness(DomElement* opt);
static void _set_selectedness(DomElement* opt, bool v);

struct SelectOptionArrayRoots {
    Rooted<Item>* options;
    Rooted<Item>* wrapped;
};

static void _collect_option(DomElement* option, void* context) {
    SelectOptionArrayRoots* roots = static_cast<SelectOptionArrayRoots*>(context);
    roots->wrapped->set(dom_wrap_element(option));
    js_array_push(roots->options->get(), roots->wrapped->get());
}

static void _collect_options(DomElement* select, Item arr) {
    // Wrapping each option can collect; both the array and wrapper stay rooted.
    RootFrame roots(2);
    Rooted<Item> options(roots, arr), wrapped(roots, ItemNull);
    SelectOptionArrayRoots context = {&options, &wrapped};
    radiant_select_walk_options(select, _collect_option, &context);
}

// Get the option's text content (concatenated descendant text, trimmed
// of leading/trailing ASCII whitespace, with internal whitespace
// collapsed per HTML spec for <option> label).
static StrView dom_option_text_view(DomElement* option, StrBuf** buffer) {
    if (!*buffer) *buffer = strbuf_new_cap(32);
    if (!*buffer) return {"", 0};
    strbuf_reset(*buffer);
    dom_option_text_normalized(option, *buffer);
    return {(*buffer)->str ? (*buffer)->str : "", (*buffer)->length};
}

// Get/set the option's selectedness. Stored as expando "__selected".
// Default falls back to the `selected` content attribute (defaultSelected).
static bool _get_selectedness(DomElement* opt) {
    if (!opt) return false;
    if (opt->has_option_selectedness()) return dom_option_is_selected(opt);
    if (!js_active_runtime_state) return dom_option_is_selected(opt);
    Item exp = expando_get_map((DomNode*)opt);
    if (exp.item != ITEM_NULL) {
        Item v = dom_realm_get_name(exp, "__selected");
        if (v.item != ITEM_NULL && !is_js_undefined(v)) return js_is_truthy(v);
    }
    return dom_option_is_selected(opt);
}
JS_FORWARD_RETURN(bool, dom_option_selectedness, (void* dom_elem), _get_selectedness, ((DomElement*)dom_elem))

// Returns true if the select's selectedness has been explicitly modified
// (via selectedIndex/value/option.selected setter), so default-reset
// behavior should NOT be applied.
// The dirty flags are element bits now (ESO112); other flags stay expandos.
static bool dom_native_dirty_get(DomElement* elem, const char* name, bool* out) {
    if (strcmp(name, "__chkDirty") == 0)   { *out = elem->checked_dirty(); return true; }
    if (strcmp(name, "__valueDirty") == 0) { *out = elem->value_dirty();   return true; }
    if (strcmp(name, "__optDirty") == 0)   { *out = elem->option_dirty();  return true; }
    if (strcmp(name, "__selDirty") == 0)   { *out = elem->select_dirty();  return true; }
    return false;
}
static bool dom_native_dirty_set(DomElement* elem, const char* name, bool v) {
    if (strcmp(name, "__chkDirty") == 0)   { elem->set_checked_dirty(v); return true; }
    if (strcmp(name, "__valueDirty") == 0) { elem->set_value_dirty(v);   return true; }
    if (strcmp(name, "__optDirty") == 0)   { elem->set_option_dirty(v);  return true; }
    if (strcmp(name, "__selDirty") == 0)   { elem->set_select_dirty(v);  return true; }
    return false;
}

static bool dom_expando_flag_is(DomElement* elem, const char* name) {
    if (!elem) return false;
    bool native = false;
    if (dom_native_dirty_get(elem, name, &native)) return native;
    Item exp = expando_get_map((DomNode*)elem);
    if (exp.item == ITEM_NULL) return false;
    Item value = dom_realm_get(exp, js_name_item(name));
    return value.item != ITEM_NULL && !is_js_undefined(value) && js_is_truthy(value);
}

static void dom_expando_flag_set(DomElement* elem, const char* name, Item value) {
    if (!elem) return;
    bool truthy = value.item != ITEM_NULL && !is_js_undefined(value) && js_is_truthy(value);
    if (dom_native_dirty_set(elem, name, truthy)) return;
    Item exp = expando_get_or_create_map((DomNode*)elem);
    if (exp.item == ITEM_NULL) return;
    dom_realm_set(exp, js_name_item(name), value);
}
JS_FORWARD_STATIC_RETURN(bool, _select_is_dirty, (DomElement* sel), dom_expando_flag_is, (sel, "__selDirty"))

// Text-control dirty value flag (input/textarea), tracked via expando so we
// can distinguish "API has been called to set value" from "value reflects
// defaultValue". Cleared by form reset.
JS_FORWARD_STATIC_RETURN(bool, _value_is_dirty, (DomElement* elem), dom_expando_flag_is, (elem, "__valueDirty"))

static bool dom_output_is_value_mode(DomElement* elem) {
    return dom_expando_flag_is(elem, "__outputValueMode");
}

static Item dom_output_default_value(DomElement* elem) {
    if (dom_output_is_value_mode(elem)) {
        Item exp = expando_get_map((DomNode*)elem);
        if (exp.item != ITEM_NULL) {
            Item stored = dom_realm_get_name(exp, "__outputDefaultValue");
            if (get_type_id(stored) == LMD_TYPE_STRING) return stored;
        }
    }
    return dom_text_content_item(elem);
}

static bool dom_output_set_text(DomElement* elem, Item value) {
    return dom_replace_text_content(elem, js_to_string(value));
}

extern "C" Item dom_text_control_set_value_bridge(void* dom_elem, Item value) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem || !tc_is_text_control_elem(elem)) return value;
    RootFrame roots(2);
    Rooted<Item> original(roots, value), text(roots, ItemNull);
    // Value carries LegacyNullToEmptyString. Other inputs use Web IDL DOMString conversion.
    text.set(get_type_id(original.get()) == LMD_TYPE_NULL ? js_name_item("") : js_to_string(original.get()));
    JS_RETURN_IF_ERROR(text.get());
    const char* s = fn_to_cstr(text.get());
    if (!s) s = "";
    if (elem->tag_name() && str_icmp_cstr(elem->tag_name(), "input") == 0) {
        const char* itype = radiant_form_control_type(elem);
        bool single_line = strcmp(itype, "text") == 0 || strcmp(itype, "search") == 0 ||
                           strcmp(itype, "tel") == 0 || strcmp(itype, "url") == 0 ||
                           strcmp(itype, "email") == 0 || strcmp(itype, "password") == 0;
        if (single_line) {
            size_t slen = text.get().get_len();
            bool has_newline = false;
            for (size_t k = 0; k < slen; k++) {
                if (s[k] == '\r' || s[k] == '\n') { has_newline = true; break; }
            }
            if (has_newline) {
                char* stripped = (char*)mem_alloc(slen + 1, MEM_CAT_JS_RUNTIME);
                if (stripped) {
                    size_t out = 0;
                    for (size_t k = 0; k < slen; k++) {
                        if (s[k] != '\r' && s[k] != '\n') stripped[out++] = s[k];
                    }
                    stripped[out] = '\0';
                    tc_set_value(elem, stripped, out);
                    mem_free(stripped);
                    dom_expando_flag_set(elem, "__valueDirty", (Item){.item = b2it(true)});
                    dom_mutation_notify(DOM_JS_MUTATION_CONTROL_VALUE,
                        (DomNode*)elem, elem->parent);
                    return original.get();
                }
            }
        }
    }
    // text-control value writes dirty live state without changing the default attribute.
    tc_set_value(elem, s, text.get().get_len());
    dom_expando_flag_set(elem, "__valueDirty", (Item){.item = b2it(true)});
    dom_mutation_notify(DOM_JS_MUTATION_CONTROL_VALUE,
        (DomNode*)elem, elem->parent);
    return original.get();
}

static Item dom_text_control_set_selection_edge(void* dom_elem, Item value,
                                                   bool start_edge) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem || !tc_is_text_control_elem(elem)) return value;
    tc_ensure_init(elem);
    int64_t v = it2i(value);
    if (v < 0) v = 0;
    uint32_t edge = (uint32_t)v;
    uint32_t start = 0;
    uint32_t end = 0;
    uint8_t direction = 0;
    DocState* state = dom_current_state();
    form_control_get_selection(state, (View*)elem,
        start_edge ? NULL : &start, start_edge ? &end : NULL, &direction);
    if (start_edge) {
        start = edge;
        if (start > end) end = start;
    } else {
        end = edge;
        if (start > end) start = end;
    }
    form_control_set_selection(state, (View*)elem, start, end, direction);
    return value;
}
JS_FORWARD_ITEM(dom_text_control_set_selection_start_bridge, (void* dom_elem, Item value), dom_text_control_set_selection_edge, (dom_elem, value, true))
JS_FORWARD_ITEM(dom_text_control_set_selection_end_bridge, (void* dom_elem, Item value), dom_text_control_set_selection_edge, (dom_elem, value, false))

static void dom_detach_all_children(DomElement* elem) {
    if (!elem) return;
    DomNode* child = elem->first_child;
    while (child) {
        DomNode* next = child->next_sibling;
        dom_pre_remove(child);
        child->parent = nullptr;
        child->next_sibling = nullptr;
        child->prev_sibling = nullptr;
        child = next;
    }
    elem->first_child = nullptr;
    elem->last_child = nullptr;
}

extern "C" Item dom_text_control_set_selection_direction_bridge(void* dom_elem, Item value) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem || !tc_is_text_control_elem(elem)) return value;
    tc_ensure_init(elem);
    uint8_t d = text_control_direction_from_item(value);
    uint32_t start = 0;
    uint32_t end = 0;
    DocState* state = dom_current_state();
    form_control_get_selection(state, (View*)elem, &start, &end, NULL);
    form_control_set_selection(state, (View*)elem, start, end, d);
    return value;
}

extern "C" Item dom_text_control_set_default_value_bridge(void* dom_elem, Item value) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem || !tc_is_text_control_elem(elem)) return value;
    const char* s = fn_to_cstr(value);
    if (!s) s = "";
    if (elem->tag_name() && str_icmp_cstr(elem->tag_name(), "textarea") == 0) {
        bool dom_children_changed = elem->first_child != nullptr || *s;
        dom_detach_all_children(elem);
        if (*s) {
            DomText* tn = DomText::create_copy(s, strlen(s), elem);
            if (tn) {
                tn->parent = lam::up(elem);
                elem->first_child = lam::own(tn);
                elem->last_child = lam::up(tn);
                dom_post_insert((DomNode*)elem, (DomNode*)tn);
            }
        }
        // defaultValue only updates the live value until script dirties value.
        if (!_value_is_dirty(elem)) {
            tc_set_value(elem, s, strlen(s));
        }
        if (dom_children_changed) {
            dom_mutation_notify();
        }
        return value;
    }
    elem->set_attribute("value", s);
    if (!_value_is_dirty(elem)) {
        tc_set_value(elem, s, strlen(s));
    }
    return value;
}

static void _set_selectedness(DomElement* opt, bool v) {
    if (!opt) return;
    // Layout can rebuild independently of a JS EvalContext, so selectedness
    // must have a native mirror rather than only living in an expando map.
    opt->set_option_selectedness(v);
    // The expando copy is the legacy read path only: _get_selectedness prefers
    // the native bit, and set_option_selectedness always marks it present, so
    // this write is redundant once the bit is set. Creating the map needs a live
    // realm (js_new_object builds out of the realm's pool), and a Lambda-only
    // page that selects an option has none — which segfaulted the moment the dom
    // package began writing selectedness (ESO113's shape, one more site).
    if (!dom_realm_active()) return;
    Item exp = expando_get_or_create_map((DomNode*)opt);
    if (exp.item == ITEM_NULL) return;
    dom_realm_set_name(exp, "__selected", (Item){.item = b2it(v)});
}

static int _select_index_from_item(Item value) {
    TypeId t = get_type_id(value);
    if (t == LMD_TYPE_INT) return (int)it2i(value); // INT_CAST_OK: option index
    if (t == LMD_TYPE_INT64) return (int)it2l(value); // INT_CAST_OK: option index
    if (t == LMD_TYPE_FLOAT) return (int)it2d(value); // INT_CAST_OK: option index
    return 0;
}

static void _select_set_selected_index(DomElement* sel, int idx) {
    if (!sel) return;
    RootFrame roots(1);
    Rooted<Item> arr(roots, js_array_new(0));
    _collect_options(sel, arr.get());
    int64_t n = js_array_length(arr.get());
    for (int64_t i = 0; i < n; i++) {
        DomElement* opt = (DomElement*)dom_unwrap_element(js_elements_get_int(arr.get(), i));
        if (!opt) continue;
        _set_selectedness(opt, (int)i == idx); // INT_CAST_OK: option index
    }
    radiant_select_sync_native_index(
        sel, idx >= 0 && idx < n ? idx : -1,
        (int)n); // INT_CAST_OK: option count
    dom_expando_flag_set(sel, "__selDirty", (Item){.item = b2it(true)});
    dom_update_selected_content(sel);
}

static void _select_select_only_option(DomElement* sel, DomElement* selected_opt) {
    if (!sel || !selected_opt) return;
    RootFrame roots(1);
    Rooted<Item> arr(roots, js_array_new(0));
    _collect_options(sel, arr.get());
    int64_t n = js_array_length(arr.get());
    int selected_index = -1;
    for (int64_t i = 0; i < n; i++) {
        DomElement* opt = (DomElement*)dom_unwrap_element(js_elements_get_int(arr.get(), i));
        if (opt) {
            bool selected = opt == selected_opt;
            _set_selectedness(opt, selected);
            if (selected) selected_index = (int)i; // INT_CAST_OK: option index
        }
    }
    radiant_select_sync_native_index(sel, selected_index,
                                       (int)n); // INT_CAST_OK: option count
    dom_update_selected_content(sel);
}

static int64_t _select_option_count_native(DomElement* select) {
    if (!select) return 0;
    int64_t count = 0;
    (void)dom_find_select_option(select, false, -1, &count);
    return count;
}

static DomElement* _select_option_at_native(DomElement* select, int64_t index) {
    if (!select || index < 0) return nullptr;
    int64_t seen = 0;
    return dom_find_select_option(select, false, index, &seen);
}

static void _select_normalize_native(DomElement* sel) {
    if (!sel) return;
    if (sel->has_attribute("multiple")) return;
    int64_t n = _select_option_count_native(sel);
    int selected_count = 0;
    int last_selected = -1;
    int first_non_disabled = -1;
    for (int64_t i = 0; i < n; i++) {
        DomElement* opt = _select_option_at_native(sel, i);
        if (!opt) continue;
        if (_get_selectedness(opt)) {
            selected_count++;
            last_selected = (int)i; // INT_CAST_OK: option index
        }
        if (first_non_disabled < 0 && !opt->has_attribute("disabled")) {
            first_non_disabled = (int)i; // INT_CAST_OK: option index
        }
    }
    int size = 0;
    const char* sz = sel->get_attribute("size");
    if (sz) { char* ep = nullptr; long v = strtol(sz, &ep, 10); if (ep != sz && v > 0) size = (int)v; }
    int chosen = -1;
    if (selected_count > 1) chosen = last_selected;
    else if (selected_count == 0 && size <= 1 && !_select_is_dirty(sel)) chosen = first_non_disabled;
    if (chosen < 0) return;
    for (int64_t i = 0; i < n; i++) {
        DomElement* opt = _select_option_at_native(sel, i);
        if (!opt) continue;
        _set_selectedness(opt, (int)i == chosen); // INT_CAST_OK: option index
    }
}

static int _select_effective_selected_index_native(DomElement* sel) {
    if (!sel) return -1;
    _select_normalize_native(sel);
    int64_t n = _select_option_count_native(sel);
    for (int64_t i = 0; i < n; i++) {
        DomElement* opt = _select_option_at_native(sel, i);
        if (!opt) continue;
        if (_get_selectedness(opt)) return (int)i; // INT_CAST_OK: option index
    }
    return -1;
}

static DomCollectionVArray* _select_collection_data(Item collection) {
    if (get_type_id(collection) != LMD_TYPE_VARRAY) return nullptr;
    DomCollectionVArray* data = (DomCollectionVArray*)virtual_host_data(collection);
    if (!data || (data->kind != DOM_VARRAY_SELECT_OPTIONS &&
                  data->kind != DOM_VARRAY_SELECT_SELECTED_OPTIONS)) return nullptr;
    return data;
}

static DomElement* _select_collection_owner(Item collection,
                                             DomCollectionVArrayKind kind) {
    DomCollectionVArray* data = _select_collection_data(collection);
    if (!data || data->kind != kind) return nullptr;
    return dom_collection_varray_owner(data);
}

extern "C" Item dom_options_collection_selected_index(Item collection) {
    DomElement* select = _select_collection_owner(
        collection, DOM_VARRAY_SELECT_OPTIONS);
    return (Item){.item = i2it(_select_effective_selected_index_native(select))};
}

extern "C" Item dom_options_collection_set_selected_index(
        Item collection, Item value) {
    DomElement* select = _select_collection_owner(
        collection, DOM_VARRAY_SELECT_OPTIONS);
    if (select) _select_set_selected_index(select, _select_index_from_item(value));
    return value;
}

extern "C" Item dom_options_collection_add(
        Item collection, Item element, Item before) {
    DomElement* select = _select_collection_owner(
        collection, DOM_VARRAY_SELECT_OPTIONS);
    if (!select) return ItemNull;
    Item args[2] = {element, before};
    return dom_element_operation_impl(
        dom_wrap_element(select), JUBE_DOM_ADD, args, 2);
}

static DomElement* _nearest_select_for_node(DomNode* node) {
    for (DomNode* cur = node; cur; cur = cur->parent) {
        if (!cur->is_element()) continue;
        DomElement* elem = cur->as_element();
        if (_is_tag(elem, "select")) return elem;
    }
    return nullptr;
}

// F8/ES19: an attribute write that feeds constraint validation or the ARIA
// mirrors must re-derive them, and a programmatic write fires no `input` event
// for the package to hang that on. Re-arming the control's init bit makes the
// next init phase re-run the same `init` handler rather than adding a second
// reflection route. Name-gated to the inputs of revalidate/reflect, so an
// unrelated attribute never schedules work; the package's own `aria-*` writes
// do not reach this hook at all.
static void dom_reinit_behavior_if_constraint_attr(DomElement* elem,
                                                      const char* attr_name) {
    if (!elem || !attr_name || !elem->form_control() || !elem->doc) return;
    static const char* kConstraintAttrs[] = {
        "type", "required", "minlength", "maxlength", "pattern",
        "min", "max", "disabled", "readonly", "value",
    };
    for (size_t i = 0; i < sizeof(kConstraintAttrs)/sizeof(kConstraintAttrs[0]); i++) {
        if (str_icmp_cstr(attr_name, kConstraintAttrs[i]) == 0) {
            dom_engine_control_invalidate_behavior((DocState*)elem->doc->state,
                                                  (View*)elem);
            return;
        }
    }
}

static void _after_image_src_set(DomElement* elem, const char* attr_name,
                                 const char* attr_value) {
    // the decoder owns intrinsic state; DOM queues completion after accepting or rejecting the source.
    if (!_is_tag(elem, "img") || str_icmp_cstr(attr_name, "src") != 0) return;
    bool pending = false;
    dom_engine_set_image_source(elem, attr_value, &pending);
}

extern "C" void dom_after_set_attribute(void* elem_ptr,
                                           const char* attr_name,
                                           const char* attr_value) {
    DomElement* elem = (DomElement*)elem_ptr;
    if (!elem || !attr_name || !attr_value) return;
    dom_cssom_owner_attribute_changed(elem, attr_name);
    dom_clear_direct_element_ref(elem, attr_name);
    dom_compile_event_attr_to_expando(elem, attr_name, attr_value);
    dom_reinit_behavior_if_constraint_attr(elem, attr_name);
    // a newly inert subtree must release focus at the attribute mutation.
    if (str_ieq_cstr(attr_name, "disabled") || str_ieq_cstr(attr_name, "inert"))
        dom_recheck_focus_in(elem);
    if (_is_tag(elem, "option") && str_icmp_cstr(attr_name, "selected") == 0) {
        DomElement* sel = _nearest_select_for_node((DomNode*)elem);
        if (sel && !sel->has_attribute("multiple")) _select_ask_for_reset(sel);
    }
    _after_image_src_set(elem, attr_name, attr_value);
    if (elem->tag() == MARKUP_NAME_CANVAS &&
        (str_icmp_cstr(attr_name, "width") == 0 || str_icmp_cstr(attr_name, "height") == 0)) {
        // Content-attribute mutations reset exactly like the reflected IDL
        // setters; both replace the authoritative bitmap and context state.
        if (!dom_provider_call(dom_canvas_engine_ops(), &DomCanvasEngineOps::reset_from_attributes, elem)) {
            log_error("canvas: could not reset backing surface from %s attribute", attr_name);
        }
        dom_canvas_reset_context(dom_wrap_element(elem));
    }
}

static bool dom_try_set_attribute_without_layout(DomElement* element, const char* name, StrView value) {
    if (!element || !element->doc || !name || !value.str || strchr(name, ':')) return false;
    bool metadata = dom_element_can_write_metadata(element, name);
    bool inner_paint = !metadata && dom_engine_inner_paint_attribute(element, name);
    bool image_sizes = element->tag() == MARKUP_NAME_IMG && !strcmp(name, "sizes");
    if (!metadata && !inner_paint && !image_sizes) return false;
    // namespace/case-sensitive writes keep the general attribute path.
    for (const char* character = name; *character; character++)
        if (*character >= 'A' && *character <= 'Z') return false;
    const char* local_name = nullptr;
    const char* uri = dom_element_attribute_namespace_uri(element, name, &local_name);
    StrView old_value = element->get_attribute_view(name);
    // identical values cannot change CSS matching; observers may still perform their own writes.
    bool same_value = old_value.str && strview_eq(&old_value, &value);
    if ((uri && *uri) || (!same_value &&
            dom_engine_attribute_has_css_dependency(element->doc, element, name))) return false;
    if (image_sizes && !same_value &&
            !dom_engine_image_sizes_preserve_selection(element, value.str, value.length)) return false;
    // synthetic writes can release the displaced value before observation.
    DomAttributeOldValue saved(element->is_synthetic() ? old_value : StrView{});
    if (element->is_synthetic()) old_value = saved.view();
    if (!dom_element_write_attribute_without_cascade(element, name, value)) return false;
    dom_after_set_attribute(element, name, value.str);
    if (dom_edit_transaction_defer_mutation(element->doc, DOM_JS_MUTATION_ATTRIBUTE,
            element, element->parent, name, old_value.str, old_value.length)) return true;
    // these writes keep the HTML box tree valid while still notifying observers.
    if (inner_paint)
        dom_engine_publish_inner_paint_attribute_write(element, name, !same_value);
    else
        radiant_dom_note_metadata_write(element, name);
    dom_mutation_notify_observers(DOM_JS_MUTATION_ATTRIBUTE, element, element->parent,
                                  name, old_value.str, old_value.length);
    dom_engine_publish_metadata_change(element->doc);
    return true;
}

extern "C" bool dom_set_non_style_metadata(void* target, const char* name, const char* value) {
    return value && dom_try_set_attribute_without_layout((DomElement*)target, name, strview_from_cstr(value));
}

extern "C" void dom_after_remove_attribute(void* elem_ptr,
                                              const char* attr_name) {
    DomElement* elem = (DomElement*)elem_ptr;
    if (!elem || !attr_name) return;
    dom_cssom_owner_attribute_changed(elem, attr_name);
    dom_clear_direct_element_ref(elem, attr_name);
    dom_clear_event_attr_expando(elem, attr_name);
    dom_reinit_behavior_if_constraint_attr(elem, attr_name);
    if (elem->tag() == MARKUP_NAME_CANVAS &&
        (str_icmp_cstr(attr_name, "width") == 0 || str_icmp_cstr(attr_name, "height") == 0)) {
        if (!dom_provider_call(dom_canvas_engine_ops(), &DomCanvasEngineOps::reset_from_attributes, elem)) {
            log_error("canvas: could not reset backing surface after removing %s", attr_name);
        }
        dom_canvas_reset_context(dom_wrap_element(elem));
    }
    if (_is_tag(elem, "select") && str_icmp_cstr(attr_name, "multiple") == 0) {
        _select_ask_for_reset(elem);
    }
}

extern "C" void dom_after_toggle_attribute_remove(void* elem_ptr,
                                                     const char* attr_name) {
    DomElement* elem = (DomElement*)elem_ptr;
    if (!elem || !attr_name) return;
    dom_cssom_owner_attribute_changed(elem, attr_name);
    // toggleAttribute historically only ran the select reset side effect for
    // removing "multiple"; keep the moved dispatch behavior-compatible.
    if (_is_tag(elem, "select") && str_icmp_cstr(attr_name, "multiple") == 0) {
        _select_ask_for_reset(elem);
    }
}

// Borrow the value attribute or build the fallback text in the caller's buffer.
static StrView dom_option_value_view(DomElement* option, StrBuf** buffer) {
    StrView value = option->get_attribute_view("value");
    return value.str ? value : dom_option_text_view(option, buffer);
}

static DomElement* dom_select_effective_option(DomElement* elem) {
    if (!elem || !_is_tag(elem, "select")) return nullptr;
    RootFrame roots(1);
    Rooted<Item> options(roots, js_array_new(0));
    _collect_options(elem, options.get());
    int64_t count = js_array_length(options.get());
    DomElement* first_non_disabled = nullptr;
    for (int64_t i = 0; i < count; i++) {
        DomElement* option = (DomElement*)dom_unwrap_element(
            js_elements_get_int(options.get(), i));
        if (!option) continue;
        if (_get_selectedness(option)) return option;
        if (!first_non_disabled &&
            !option->has_attribute("disabled")) {
            first_non_disabled = option;
        }
    }

    const char* size_attr = elem->get_attribute("size");
    int size = 0;
    if (size_attr) {
        char* end = nullptr;
        long parsed = strtol(size_attr, &end, 10);
        if (end != size_attr && parsed > 0) {
            size = (int)parsed; // INT_CAST_OK: HTML select size
        }
    }
    if (!elem->has_attribute("multiple") && size <= 1 &&
        first_non_disabled && !_select_is_dirty(elem)) {
        return first_non_disabled;
    }
    return nullptr;
}

extern "C" Item dom_select_value_bridge(void* element) {
    DomElement* option = dom_select_effective_option((DomElement*)element);
    if (!option) return js_name_item("");
    StrBuf* buffer = nullptr;
    Item result = dom_string_from_view(dom_option_value_view(option, &buffer));
    strbuf_free(buffer);
    return result;
}

// Return index of `opt` within its owner select's options list (-1 if not
// in any select).
static int _option_index_in_select(DomElement* opt) {
    DomElement* sel = dom_select_option_owner(opt);
    if (!sel) return -1;
    Item arr = js_array_new(0);
    _collect_options(sel, arr);
    int64_t n = js_array_length(arr);
    for (int64_t i = 0; i < n; i++) {
        Item it = js_elements_get_int(arr, i);
        DomElement* ce = (DomElement*)dom_unwrap_element(it);
        if (ce == opt) return (int)i; // INT_CAST_OK: option index
    }
    return -1;
}

// Run "ask for a reset" algorithm on a <select>: ensures exactly one option
// is selectedness=true for non-multiple selects. If multiple options had
// selectedness, only the LAST one in tree order remains selected. If none
// had selectedness, the first non-disabled option is selected.
static bool _select_reset_get(DomElement* option, void*) {
    return _get_selectedness(option);
}

static void _select_reset_set(DomElement* option, bool selected, void*) {
    _set_selectedness(option, selected);
}

static void _select_ask_for_reset(DomElement* sel) {
    const RadiantSelectResetOps operations = {_select_reset_get, _select_reset_set, nullptr};
    int selected_index = -1, option_count = 0;
    if (radiant_select_reset(sel, &operations, &selected_index, &option_count))
        radiant_select_sync_native_index(sel, selected_index, option_count);
    dom_update_selected_content(sel);
}

extern "C" void dom_after_default_selected_set(void* dom_elem, bool selected) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem) return;
    bool dirty = dom_expando_flag_is(elem, "__optDirty");
    if (dirty) return;
    // defaultSelected only drives live selectedness while the option is clean.
    _set_selectedness(elem, selected);
    DomElement* sel = dom_select_option_owner(elem);
    if (sel) _select_ask_for_reset(sel);
}
JS_FORWARD_VOID( dom_after_select_multiple_removed, (void* dom_elem), _select_ask_for_reset, ((DomElement*)dom_elem))

static int dom_select_apply_value(DomElement* elem, StrView value) {
    RootFrame roots(1);
    Rooted<Item> arr(roots, js_array_new(0));
    _collect_options(elem, arr.get());
    int64_t n = js_array_length(arr.get());
    int found = -1;
    StrBuf* buffer = nullptr;
    for (int64_t i = 0; i < n; i++) {
        DomElement* opt = (DomElement*)dom_unwrap_element(js_elements_get_int(arr.get(), i));
        if (!opt) continue;
        StrView option_value = dom_option_value_view(opt, &buffer);
        if (strview_eq(&option_value, &value)) { found = (int)i; break; } // INT_CAST_OK: option index
    }
    strbuf_free(buffer);
    for (int64_t i = 0; i < n; i++) {
        DomElement* opt = (DomElement*)dom_unwrap_element(js_elements_get_int(arr.get(), i));
        if (!opt) continue;
        _set_selectedness(opt, found >= 0 && (int)i == found); // INT_CAST_OK: option index
    }
    radiant_select_sync_native_index(elem, found,
        (int)n); // INT_CAST_OK: option count
    dom_update_selected_content(elem);
    return found;
}

extern "C" void dom_select_set_value_bridge(void* dom_elem, const char* value) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem) return;
    dom_select_apply_value(elem, strview_from_cstr(value));
    dom_expando_flag_set(elem, "__selDirty", (Item){.item = b2it(true)});
}
JS_FORWARD_VOID( dom_select_set_selected_index_bridge, (void* dom_elem, Item value), _select_set_selected_index, ((DomElement*)dom_elem, _select_index_from_item(value)))

extern "C" void dom_select_set_length_bridge(void* dom_elem, Item value) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem) return;
    int new_len = 0;
    TypeId t = get_type_id(value);
    if (t == LMD_TYPE_INT) new_len = (int)it2i(value); // INT_CAST_OK: option count
    else if (t == LMD_TYPE_FLOAT) {
        // self-tagged float Items have no boxed payload; select length uses
        // the shared numeric decoder before truncating to a DOM option count.
        new_len = (int)it2d(value); // INT_CAST_OK: option count
    }
    if (new_len < 0) new_len = 0;
    Item arr = js_array_new(0);
    _collect_options(elem, arr);
    int64_t cur = js_array_length(arr);
    if (new_len > cur) {
        int to_add = new_len - (int)cur; // INT_CAST_OK: option count
        DomDocument* doc = elem->doc;
        for (int i = 0; i < to_add; i++) {
            if (!doc || !doc->input) break;
            MarkBuilder builder(doc->input);
            Item nat_item = builder.element("option").final();
            Element* nat = nat_item.element;
            DomElement* opt = dom_element_create(doc, "option", nat);
            if (!opt) break;
            opt->parent = lam::up(elem);
            if (!elem->first_child) {
                elem->first_child = lam::own(opt);
                elem->last_child = lam::up(opt);
            } else {
                DomNode* last = elem->last_child;
                last->next_sibling = lam::own(opt);
                opt->prev_sibling = lam::up(last);
                elem->last_child = lam::up(opt);
            }
        }
    } else if (new_len < cur) {
        for (int64_t i = cur - 1; i >= new_len; i--) {
            DomElement* opt = (DomElement*)dom_unwrap_element(js_elements_get_int(arr, i));
            if (!opt) continue;
            DomNode* on = (DomNode*)opt;
            DomNode* parent = on->parent;
            if (!parent) continue;
            DomElement* pe = (DomElement*)parent;
            if (on->prev_sibling) on->prev_sibling->next_sibling = on->next_sibling;
            else pe->first_child = on->next_sibling;
            if (on->next_sibling) on->next_sibling->prev_sibling = on->prev_sibling;
            else pe->last_child = on->prev_sibling;
            on->parent = nullptr;
            on->next_sibling = nullptr;
            on->prev_sibling = nullptr;
        }
    }
    // select.length mutates the option subtree, so keep the JS mutation ledger authoritative.
    dom_mutation_notify();
}

static void dom_apply_option_selected(DomElement* elem, bool selected) {
    _set_selectedness(elem, selected);
    dom_expando_flag_set(elem, "__optDirty", (Item){.item = b2it(true)});
    // Explicit option.selected wins in non-multiple selects, then refreshes
    // cached selectedOptions exactly as the fallback setter did.
    DomElement* sel = dom_select_option_owner(elem);
    if (sel && selected && !sel->has_attribute("multiple")) {
        _select_select_only_option(sel, elem);
    } else if (sel) {
        _select_ask_for_reset(sel);
    }
}

extern "C" void dom_set_option_selected_dirty(void* dom_elem, bool selected) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem) return;
    dom_apply_option_selected(elem, selected);
}

extern "C" void dom_set_option_text_bridge(void* dom_elem, const char* value) {
    // the shared replacement also updates the backing tree and leaves no child for empty text.
    dom_replace_text_content(static_cast<DomElement*>(dom_elem), js_name_item(value ? value : ""));
}

// For a <select required> element, returns true iff no <option> is
// "valueMissing" for a <select required>: the select has no selected option,
// OR all selected options are placeholder label options.
// A placeholder label option = the first option child of the select whose
// value is "" AND text is empty. Only applies when display size is 1 and
// multiple is unset; otherwise placeholders are not recognized.
typedef struct SelectValidityScan {
    DomElement* select;
    DomElement* first_option;
    DomElement* first_enabled;
    DomElement* placeholder;
    bool is_listbox;
    bool any_selected;
    bool any_non_placeholder_selected;
} SelectValidityScan;

static bool _select_validity_visit(DomElement* elem, void* context) {
    SelectValidityScan* scan = (SelectValidityScan*)context;
    if (_is_tag(elem, "select")) return false;
    if (!_is_tag(elem, "option") || dom_select_option_owner(elem) != scan->select) {
        return true;
    }
    if (!scan->first_option) {
        scan->first_option = elem;
        if (!scan->is_listbox && elem->parent == (DomNode*)scan->select) {
            StrBuf* buffer = nullptr;
            if (!dom_option_value_view(elem, &buffer).length) scan->placeholder = elem;
            strbuf_free(buffer);
        }
    }
    if (!scan->first_enabled && !elem->has_attribute("disabled")) {
        scan->first_enabled = elem;
    }
    if (_get_selectedness(elem)) {
        scan->any_selected = true;
        if (elem != scan->placeholder) scan->any_non_placeholder_selected = true;
    }
    return true;
}

static bool _select_value_missing(DomElement* sel) {
    if (!sel) return true;
    int size = 0;
    const char* sz = sel->get_attribute("size");
    if (sz) { char* ep = nullptr; long v = strtol(sz, &ep, 10); if (ep != sz && v > 0) size = (int)v; }
    bool is_listbox = sel->has_attribute("multiple") || size > 1;
    // Native traversal keeps the same option order when initial CSS matching
    // runs before a JS realm can allocate the usual options array.
    SelectValidityScan scan = {sel, nullptr, nullptr, nullptr,
        is_listbox, false, false};
    dom_walk_elements(sel->first_child, _select_validity_visit, &scan);
    if (!scan.first_option) return true;
    // Apply default-reset: if no option selected and not dirty/listbox, the
    // first non-disabled option counts as selected.
    if (!scan.any_selected && !is_listbox && !_select_is_dirty(sel) &&
        scan.first_enabled != scan.placeholder) {
        scan.any_non_placeholder_selected = scan.first_enabled != nullptr;
    }
    return !scan.any_non_placeholder_selected;
}

// ----------------------------------------------------------------------
// F-3: Form reset algorithm
// ----------------------------------------------------------------------

// Reset a single form-control element to its default state, per HTML
// spec §4.10.21.4 "Form reset" + each control's reset algorithm.
static void _reset_form_control(DomElement* elem) {
    if (!elem || !elem->tag_name()) return;
    dom_set_user_validity(elem, false);
    const char* tag = elem->tag_name();
    if (str_icmp_cstr(tag, "input") == 0) {
        const char* itype = radiant_form_control_type(elem);
        if (strcmp(itype, "checkbox") == 0 || strcmp(itype, "radio") == 0) {
            // checked := defaultChecked (presence of "checked" content attr)
            bool default_checked = elem->has_attribute("checked");
            _set_checkedness(elem, default_checked);
            elem->clear_input_checkedness();
            // Clear dirty checkedness flag.
            dom_expando_flag_set(elem, "__chkDirty", (Item){.item = ITEM_NULL});
            return;
        }
        if (strcmp(itype, "submit") == 0 || strcmp(itype, "reset") == 0 ||
            strcmp(itype, "button") == 0 || strcmp(itype, "image") == 0 ||
            strcmp(itype, "hidden") == 0 || strcmp(itype, "file") == 0) {
            // File reset clears the selected FileList; its public value is
            // derived from that list and must never restore the value attribute.
            if (strcmp(itype, "file") == 0) {
                radiant_input_set_files(elem, ItemNull);
                dom_engine_input_set_live_value(elem, "");
            }
            return;
        }
        RadiantInputValueKind value_kind = (RadiantInputValueKind)dom_engine_input_value_kind(itype);
        if (value_kind != RADIANT_INPUT_VALUE_TEXT &&
            value_kind != RADIANT_INPUT_VALUE_UNSUPPORTED) {
            dom_engine_input_reset_live_value(elem);
            return;
        }
        // Text-like input: value := defaultValue (= value attribute)
        if (tc_is_text_control_elem(elem)) {
            tc_ensure_init(elem);
            const char* dv = elem->get_attribute("value");
            if (!dv) dv = "";
            tc_set_value(elem, dv, strlen(dv));
            dom_expando_flag_set(elem, "__valueDirty", (Item){.item = ITEM_NULL});
        }
        return;
    }
    if (str_icmp_cstr(tag, "textarea") == 0) {
        if (tc_is_text_control_elem(elem)) {
            tc_ensure_init(elem);
            // textarea defaultValue = descendant text content of original markup
            StrBuf* sb = strbuf_new_cap(64);
            dom_collect_text_content((DomNode*)elem, sb);
            const char* s = sb->str ? sb->str : "";
            tc_set_value(elem, s, sb->length);
            dom_expando_flag_set(elem, "__valueDirty", (Item){.item = ITEM_NULL});
            strbuf_free(sb);
        }
        return;
    }
    if (str_icmp_cstr(tag, "select") == 0) {
        // Reset selectedness of all options to their defaults, then run
        // ask-for-reset for non-multiple selects.
        RootFrame roots(1);
        Rooted<Item> arr(roots, js_array_new(0));
        _collect_options(elem, arr.get());
        int64_t n = js_array_length(arr.get());
        for (int64_t i = 0; i < n; i++) {
            DomElement* opt = (DomElement*)dom_unwrap_element(js_elements_get_int(arr.get(), i));
            if (!opt) continue;
            // Default selectedness = presence of "selected" content attribute
            _set_selectedness(opt, opt->has_attribute("selected"));
            // Clear per-option dirty selectedness flag.
            dom_expando_flag_set(opt, "__optDirty", (Item){.item = ITEM_NULL});
        }
        // Clear the dirty flag so default-reset rules apply again.
        dom_expando_flag_set(elem, "__selDirty", (Item){.item = ITEM_NULL});
        if (!elem->has_attribute("multiple")) {
            _select_ask_for_reset(elem);
        }
        return;
    }
    if (str_icmp_cstr(tag, "output") == 0) {
        Item default_value = dom_output_default_value(elem);
        // Reset restores the saved default and returns the output to default mode.
        if (!dom_replace_text_content(elem, default_value)) return;
        dom_expando_flag_set(elem, "__outputValueMode", ItemNull);
        dom_expando_flag_set(elem, "__outputDefaultValue", ItemNull);
        return;
    }
}

// Run the HTML form reset algorithm on a form element. Walks all listed
// controls associated with this form (whether descendants or associated by
// the `form="<id>"` attribute) and resets each. Caller is responsible for
// dispatching the "reset" event before invoking; this just runs the
// per-control reset steps.
// Reset pass over a form's controls. The descendant pass owns any control
// whose nearest enclosing form is this one; the associated pass, run over the
// whole document afterwards, owns only controls that name the form through
// their `form` attribute, and skips the form's own subtree so a control is
// never reset twice.
typedef struct FormResetCtx {
    DomElement* form_elem;
    DomElement* doc_root;
    bool associated_only;
} FormResetCtx;

static bool _is_form_control_tag(DomElement* elem) {
    return elem->tag_name() &&
        (str_icmp_cstr(elem->tag_name(), "input") == 0 ||
         str_icmp_cstr(elem->tag_name(), "textarea") == 0 ||
         str_icmp_cstr(elem->tag_name(), "select") == 0 ||
         str_icmp_cstr(elem->tag_name(), "output") == 0);
}

// nearest ancestor <form> of `elem`, stopping at (and including) `limit`
static DomElement* _nearest_enclosing_form(DomElement* elem, DomElement* limit) {
    for (DomNode* p = elem->parent; p; p = p->parent) {
        if (p == (DomNode*)limit) return limit;
        if (!p->is_element()) continue;
        DomElement* pe = (DomElement*)p;
        if (pe->tag_name() && str_icmp_cstr(pe->tag_name(), "form") == 0) return pe;
    }
    return NULL;
}

static bool _form_reset_visit(DomElement* elem, void* ctx) {
    FormResetCtx* state = (FormResetCtx*)ctx;
    if (state->associated_only && elem == state->form_elem) return false;
    if (!elem->tag_name()) return false;
    if (_is_form_control_tag(elem)) {
        const char* form_attr = elem->get_attribute("form");
        DomElement* owner = NULL;
        if (form_attr && *form_attr) {
            owner = state->doc_root
                ? dom_find_element_by_id(state->doc_root, form_attr) : NULL;
        } else if (!state->associated_only) {
            owner = _nearest_enclosing_form(elem, state->form_elem);
        }
        if (owner == state->form_elem) _reset_form_control(elem);
    }
    return true;
}

static void _run_form_reset(DomElement* form_elem) {
    if (!form_elem) return;
    DomDocument* doc = _js_current_document;
    DomElement* doc_root = doc ? doc->root : nullptr;
    // Determine if form is connected to the document.
    bool form_in_doc = false;
    if (doc_root) {
        DomNode* p = (DomNode*)form_elem;
        while (p) {
            if (p == (DomNode*)doc_root) { form_in_doc = true; break; }
            p = p->parent;
        }
    }
    // First pass: descendant controls (always walk these).
    FormResetCtx reset_ctx = { form_elem, doc_root, false };
    dom_walk_elements(form_elem->first_child, _form_reset_visit, &reset_ctx);
    // For associated controls (via `form` attribute) outside the form
    // subtree, walk the rest of the document — but skip the form_elem
    // subtree to avoid double-resetting.
    if (form_in_doc && doc_root && doc_root != form_elem) {
        reset_ctx.associated_only = true;
        dom_walk_elements((DomNode*)doc_root, _form_reset_visit, &reset_ctx);
    }
}

// Constraint validation for a radio group: does any control with this name in
// the same form scope carry `checked`, and does any of them carry `required`?
typedef struct RadioGroupScanCtx {
    const char* name;
    DomElement* form_scope;
    bool* any_checked;
    bool* any_required;
} RadioGroupScanCtx;

static bool _radio_group_visit(DomElement* elem, void* ctx) {
    RadioGroupScanCtx* state = (RadioGroupScanCtx*)ctx;
    if (!elem->tag_name() || str_icmp_cstr(elem->tag_name(), "input") != 0) return true;
    if (strcmp(dom_input_type_lower(elem), "radio") != 0) return true;
    const char* name = elem->get_attribute("name");
    if (!name || strcmp(name, state->name) != 0) return true;
    if (dom_find_form_owner(elem) == state->form_scope) {
        if (dom_get_checkedness(elem)) *state->any_checked = true;
        if (elem->has_attribute("required")) *state->any_required = true;
    }
    return true;
}

static bool dom_radio_group_has_checked(DomElement* element) {
    if (!element) return false;
    const char* name = element->get_attribute("name");
    if (!name || !name[0]) return dom_get_checkedness(element);
    DomNode* root = element;
    while (root->parent) root = root->parent;
    bool any_checked = false;
    bool any_required = false;
    RadioGroupScanCtx context = {
        name, dom_find_form_owner(element), &any_checked, &any_required
    };
    dom_walk_elements(root, _radio_group_visit, &context);
    return any_checked;
}

typedef struct DomValiditySnapshot {
#define DOM_VALIDITY_FIELD(name, js, field) bool field;
#include "dom_validity_fields.def"
#undef DOM_VALIDITY_FIELD
} DomValiditySnapshot;

static DomValiditySnapshot dom_compute_validity(DomElement* elem) {
    bool value_missing   = false;
    bool type_mismatch   = false;
    bool pattern_mismatch = false;
    bool too_long        = false; // always false: requires interactive editing
    bool too_short       = false; // always false: requires interactive editing
    bool range_overflow  = false;
    bool range_underflow = false;
    bool step_mismatch   = false;
    bool bad_input       = false; // always false in headless
    bool custom_error    = false;

    // Elements barred from constraint validation (disabled, readonly,
    // hidden, datalist descendants, etc.) report all suffering flags
    // as false. customError flag is also suppressed since checkValidity
    // returns true for barred elements.
    bool barred = !elem || _elem_is_barred(elem);

    if (elem) {
        // customError
        if (elem->form_storage() && elem->form_storage()->custom_validity_msg &&
            elem->form_storage()->custom_validity_msg[0] != '\0') {
            custom_error = true;
        }

        const char* tag = elem->tag_name() ? elem->tag_name() : "";
        const char* val = dom_form_control_current_value(elem);
        bool val_empty = dom_element_value_is_empty(elem, val);

        // Typed value setters already sanitize through the module codec. Keeping
        // validity on that same grammar prevents calendar and step semantics
        // from disagreeing with the value exposed through the IDL.
        if (!val_empty && str_icmp_cstr(tag, "input") == 0) {
            char sanitized[128];
            dom_engine_input_value_sanitize(dom_input_type_lower(elem), val,
                                          sanitized, sizeof(sanitized));
            val_empty = sanitized[0] == '\0';
        }

        // valueMissing
        // Special-case radio: valueMissing applies to ALL members of the
        // group when any member is required and none is checked, even if
        // this particular element does not carry the required attribute.
        bool radio_handled = false;
        if (str_icmp_cstr(tag, "input") == 0) {
            const char* itype0 = dom_input_type_lower(elem);
            if (strcmp(itype0, "radio") == 0) {
                radio_handled = true;
                const char* rname = elem->get_attribute("name");
                bool elem_connected = dom_is_connected(elem);
                bool own_required = elem->has_attribute("required");
                if (!rname || !*rname) {
                    // Empty/missing name → no group. WPT expects
                    // valueMissing=false even if required.
                    value_missing = false;
                } else if (!elem_connected) {
                    value_missing = own_required && !dom_get_checkedness(elem);
                } else {
                    // Find the ancestor <form>, if any.
                    DomElement* form_scope = nullptr;
                    for (DomNode* p = elem->parent; p; p = p->parent) {
                        if (p->is_element()) {
                            DomElement* pe = (DomElement*)p;
                            if (pe->tag_name() && str_icmp_cstr(pe->tag_name(), "form") == 0) {
                                form_scope = pe; break;
                            }
                        }
                    }
                    DomElement* root = form_scope;
                    if (!root) {
                        DomNode* top = elem;
                        while (top->parent) top = top->parent;
                        root = top->is_element() ? top->as_element() : nullptr;
                    }
                    bool any_checked = false;
                    bool any_required = own_required;
                    RadioGroupScanCtx scan_ctx = {
                        rname, form_scope, &any_checked, &any_required
                    };
                    if (root) dom_walk_elements(root->first_child, _radio_group_visit, &scan_ctx);
                    value_missing = any_required && !any_checked;
                }
            }
        }

        if (!radio_handled && elem->has_attribute("required")) {
            if (str_icmp_cstr(tag, "input") == 0) {
                const char* itype = dom_input_type_lower(elem);
                if (strcmp(itype, "checkbox") == 0) {
                    value_missing = !dom_get_checkedness(elem);
                } else if (strcmp(itype, "file") == 0) {
                    if (js_active_runtime_state) {
                        Item files = radiant_input_files(elem);
                        value_missing = get_type_id(files) != LMD_TYPE_ARRAY ||
                                        js_array_length(files) == 0;
                    } else {
                        value_missing = true;
                    }
                } else {
                    value_missing = val_empty;
                }
            } else if (str_icmp_cstr(tag, "select") == 0) {
                // select with required: missing iff no option selected
                // OR the selected option has empty value.
                value_missing = _select_value_missing(elem);
            } else {
                value_missing = val_empty;
            }
        }

        // typeMismatch: email / url with non-empty invalid value
        if (!val_empty && str_icmp_cstr(tag, "input") == 0) {
            const char* itype = dom_input_type_lower(elem);
            if (strcmp(itype, "email") == 0) {
                // simple email check: must contain @
                type_mismatch = (strchr(val, '@') == nullptr);
            } else if (strcmp(itype, "url") == 0) {
                // simple url check: must start with a scheme like https:// or http://
                type_mismatch = !(strncmp(val, "http://", 7) == 0 ||
                                  strncmp(val, "https://", 8) == 0 ||
                                  strncmp(val, "ftp://", 6) == 0 ||
                                  strncmp(val, "ftps://", 7) == 0 ||
                                  strncmp(val, "file://", 7) == 0 ||
                                  strncmp(val, "blob:", 5) == 0 ||
                                  strncmp(val, "data:", 5) == 0);
            }
        }

        // patternMismatch: pattern attr + non-empty value + regex doesn't match
        if (!val_empty && !type_mismatch && str_icmp_cstr(tag, "input") == 0) {
            const char* pattern = elem->get_attribute("pattern");
            if (pattern && *pattern) {
                // HTML pattern anchors the whole value (^(?:pattern)$)
                // Build anchored pattern
                size_t plen = strlen(pattern);
                char* full_pattern = mem_join3("^(?:", 4, pattern, plen, ")$", 2,
                                               MEM_CAT_JS_RUNTIME);
                if (full_pattern) {
                    if (js_active_runtime_state) {
                        Item re = js_create_regex(full_pattern,
                            (int)strlen(full_pattern), "", 0);
                        Item result = js_regex_test(re, js_name_item(val));
                        pattern_mismatch = !((result.item & 0xFF) != 0 &&
                            result.item != ITEM_NULL);
                    } else {
                        re2::RE2::Options options = lam::re2_glue_default_options();
                        re2::RE2* re = lam::re2_glue_compile(full_pattern,
                            strlen(full_pattern), options, "dom-validity");
                        if (re) {
                            pattern_mismatch = !re2::RE2::FullMatch(val, *re);
                            lam::re2_glue_release(re);
                        }
                    }
                    mem_free(full_pattern);
                }
            }
        }

        // Numeric value states share their scalar conversion and step base with
        // valueAsNumber/stepUp, including ISO week and calendar-month rules.
        if (!val_empty && str_icmp_cstr(tag, "input") == 0) {
            const char* itype = dom_input_type_lower(elem);
            RadiantInputValidity typed = {};
            dom_engine_input_value_validate(itype, val,
                elem->get_attribute("min"),
                elem->get_attribute("max"),
                elem->get_attribute("step"), &typed);
            range_overflow = typed.range_overflow;
            range_underflow = typed.range_underflow;
            step_mismatch = typed.step_mismatch;
        }
    }

    bool valid = !(value_missing || type_mismatch || pattern_mismatch || too_long ||
                   too_short || range_overflow || range_underflow || step_mismatch ||
                   bad_input || custom_error);

    // Per HTML spec, the suffering-from-being-missing algorithm requires
    // the element to be "mutable" — only for text-like inputs and
    // textareas. Checkbox/radio/select/file controls keep their
    // valueMissing flag even when barred (they're not "mutable" per say,
    // but their suffering condition isn't gated on mutability).
    if (barred) {
        const char* tag = elem ? elem->tag_name() : "";
        bool is_input = elem && tag && str_icmp_cstr(tag, "input") == 0;
        bool gate_value_missing = false;
        if (is_input) {
            const char* itype = dom_input_type_lower(elem);
            // gate for text-like types only
            if (strcmp(itype, "checkbox") != 0 && strcmp(itype, "radio") != 0 &&
                strcmp(itype, "file") != 0) {
                gate_value_missing = true;
            }
        } else if (tag && (str_icmp_cstr(tag, "textarea") == 0 ||
                           str_icmp_cstr(tag, "select") == 0)) {
            // textarea is text-like; select per spec also gated.
            // WPT shows select expected==expectedImmutable so gate it.
            gate_value_missing = (str_icmp_cstr(tag, "textarea") == 0);
        }
        if (gate_value_missing) value_missing = false;
        too_long = false;
        too_short = false;
        valid = !(value_missing || type_mismatch || pattern_mismatch ||
                  range_overflow || range_underflow || step_mismatch ||
                  bad_input || custom_error);
    }

    return {value_missing, type_mismatch, pattern_mismatch, too_long,
        too_short, range_underflow, range_overflow, step_mismatch, bad_input,
        custom_error, valid};
}

static Item _build_validity_state(DomElement* elem) {
    // validity is a live view; retained getters must observe later control edits.
    return dom_wrap_validity_state(elem);
}

extern "C" Item dom_validity_state_flag(Item state, Item name) {
    if (get_type_id(state) != LMD_TYPE_VMAP || !state.vmap ||
        state.vmap->host_type != jube_iface_type_by_name("validity_state", 14) ||
        !state.vmap->host_data) {
        return dom_realm_throw_type_error("ValidityState getter called on incompatible receiver");
    }
    DomElement* elem = (DomElement*)state.vmap->host_data;
    DomValiditySnapshot validity = dom_compute_validity(elem);
    String* property = get_type_id(name) == LMD_TYPE_STRING ? it2s(name) : nullptr;
    if (!property) return make_js_undefined();
#define DOM_VALIDITY_FIELD(member, js, field) \
    if (str_eq_const(property->chars, property->len, #js)) return (Item){.item = b2it(validity.field)};
#include "dom_validity_fields.def"
#undef DOM_VALIDITY_FIELD
    return make_js_undefined();
}
static bool dom_is_constraint_control(DomElement* elem) {
    if (!elem || !elem->tag_name() || _elem_is_barred(elem)) return false;
    return str_icmp_cstr(elem->tag_name(), "input") == 0 ||
           str_icmp_cstr(elem->tag_name(), "select") == 0 ||
           str_icmp_cstr(elem->tag_name(), "textarea") == 0 ||
           str_icmp_cstr(elem->tag_name(), "button") == 0;
}

typedef struct DomInvalidDescendantScan {
    DomElement* scope;
    bool by_form_owner;
    bool found_invalid;
} DomInvalidDescendantScan;

static bool dom_invalid_descendant_visit(DomElement* element, void* context) {
    DomInvalidDescendantScan* scan = (DomInvalidDescendantScan*)context;
    if (scan->found_invalid) return false;
    if (dom_is_constraint_control(element) &&
        (!scan->by_form_owner || dom_find_form_owner(element) == scan->scope) &&
        !dom_compute_validity(element).valid) {
        scan->found_invalid = true;
        return false;
    }
    return true;
}

extern "C" int dom_css_element_matches_validity(void* element_ptr,
        bool invalid, bool user) {
    DomElement* element = (DomElement*)element_ptr;
    if (!element || !element->tag_name()) return 0;
    const char* tag = element->tag_name();
    bool form = str_icmp_cstr(tag, "form") == 0;
    bool fieldset = str_icmp_cstr(tag, "fieldset") == 0;
    if (user && (form || fieldset ||
        (str_icmp_cstr(tag, "input") != 0 &&
         str_icmp_cstr(tag, "textarea") != 0 &&
         str_icmp_cstr(tag, "select") != 0))) return 0;
    if (form || fieldset) {
        DomInvalidDescendantScan scan = {element, form, false};
        if (form) {
            DomNode* root = element;
            while (root->parent) root = root->parent;
            dom_walk_elements(root, dom_invalid_descendant_visit, &scan);
        } else {
            dom_walk_elements(element->first_child, dom_invalid_descendant_visit,
                &scan);
        }
        return scan.found_invalid == invalid;
    }
    if (!dom_is_constraint_control(element) ||
        (user && !element->user_validity())) return 0;
    return (!dom_compute_validity(element).valid) == invalid;
}

extern "C" void dom_set_user_validity(void* element_ptr, bool value) {
    DomElement* element = (DomElement*)element_ptr;
    if (!element || element->user_validity() == value) return;
    element->set_user_validity(value);
    // User validity can change without a value change (for example submit).
    dom_mutation_notify(DOM_JS_MUTATION_CONTROL_VALUE, element);
}

typedef struct DomFormUserValidityScan {
    DomElement* form;
    bool changed;
} DomFormUserValidityScan;

static bool dom_form_user_validity_visit(DomElement* element, void* context) {
    DomFormUserValidityScan* scan = (DomFormUserValidityScan*)context;
    if (element->tag_name() &&
        (_is_tag(element, "input") || _is_tag(element, "textarea") ||
         _is_tag(element, "select")) &&
        dom_find_form_owner(element) == scan->form &&
        !element->user_validity()) {
        element->set_user_validity(true);
        scan->changed = true;
    }
    return true;
}

extern "C" void dom_form_mark_user_validity(void* form_ptr) {
    DomElement* form = (DomElement*)form_ptr;
    if (!_is_tag(form, "form")) return;
    DomNode* root = form;
    while (root->parent) root = root->parent;
    DomFormUserValidityScan scan = {form, false};
    dom_walk_elements(root, dom_form_user_validity_visit, &scan);
    if (scan.changed) dom_mutation_notify(DOM_JS_MUTATION_CONTROL_VALUE, form);
}

static void dom_dispatch_invalid_event(Item target_item) {
    // Event target assignment uses the native Event record during dispatch.
    RootFrame roots(2);
    Rooted<Item> target_root(roots, target_item);
    Rooted<Item> event_root(roots,
        js_create_event("invalid", /*bubbles=*/false, /*cancelable=*/true));
    dom_dispatch_event(target_root.get(), event_root.get());
}

static void dom_check_form_control_descendants(DomNode* node, bool* all_valid) {
    while (node) {
        if (node->is_element()) {
            DomElement* elem = node->as_element();
            if (dom_is_constraint_control(elem)) {
                if (!dom_compute_validity(elem).valid) {
                    if (all_valid) *all_valid = false;
                    dom_dispatch_invalid_event(dom_wrap_element(elem));
                }
            }
            dom_check_form_control_descendants(elem->first_child, all_valid);
        }
        node = node->next_sibling;
    }
}

extern "C" Item dom_form_reset_bridge(Item form_item) {
    DomElement* elem = (DomElement*)dom_unwrap_element(form_item);
    if (!elem || !elem->tag_name() || str_icmp_cstr(elem->tag_name(), "form") != 0) {
        return make_js_undefined();
    }
    Item ev = js_create_event("reset", /*bubbles=*/true, /*cancelable=*/true);
    dom_realm_set_cstr(ev, "isTrusted", (Item){.item = ITEM_TRUE});
    Item dispatched = dom_dispatch_event(form_item, ev);
    if (dispatched.item == ITEM_FALSE) return make_js_undefined();
    _run_form_reset(elem);
    return make_js_undefined();
}

static Item dom_check_or_report_validity(Item elem_item, bool report) {
    (void)report;
    DomElement* elem = (DomElement*)dom_unwrap_element(elem_item);
    if (!elem || !elem->tag_name()) return (Item){.item = ITEM_TRUE};

    if (str_icmp_cstr(elem->tag_name(), "form") == 0) {
        bool all_valid = true;
        dom_check_form_control_descendants(elem->first_child, &all_valid);
        return (Item){.item = b2it(all_valid)};
    }

    if (_elem_is_barred(elem)) return (Item){.item = ITEM_TRUE};
    bool is_valid = dom_compute_validity(elem).valid;
    if (!is_valid) {
        dom_dispatch_invalid_event(elem_item);
    }
    return (Item){.item = b2it(is_valid)};
}
JS_FORWARD_ITEM(dom_check_validity_bridge, (Item elem_item), dom_check_or_report_validity, (elem_item, false))
JS_FORWARD_ITEM(dom_report_validity_bridge, (Item elem_item), dom_check_or_report_validity, (elem_item, true))

static DomElement* dom_first_invalid_control(DomNode* node) {
    for (DomNode* current = node; current; current = current->next_sibling) {
        if (!current->is_element()) continue;
        DomElement* elem = current->as_element();
        if (dom_is_constraint_control(elem)) {
            if (!dom_compute_validity(elem).valid) {
                return elem;
            }
        }
        DomElement* nested = dom_first_invalid_control(elem->first_child);
        if (nested) return nested;
    }
    return nullptr;
}

// Interactive submission focuses the first invalid control after the invalid
// events have fired. The validity computation remains shared with the public
// checkValidity/reportValidity bridges; this helper only supplies the focus
// side effect required by the form submission policy.
extern "C" bool dom_focus_first_invalid_form_control(void* form_ptr) {
    DomElement* form = (DomElement*)form_ptr;
    if (!form || !form->tag_name() || str_icmp_cstr(form->tag_name(), "form") != 0) {
        return false;
    }
    DomElement* invalid = dom_first_invalid_control(form->first_child);
    if (!invalid) return false;
    dom_focus_method_bridge((void*)invalid, true);
    return true;
}

// ----------------------------------------------------------------------
// ----------------------------------------------------------------------
// F-0: reflected IDL attributes.
//
// One row per (IDL name, content attribute) pair states which elements
// reflect it and how the value is typed. The five predicates below are all
// filtered lookups over this table; they used to be five hand-written
// strcmp/strcasecmp chains that disagreed about which elements support what
// (see C0.5).
//   X(idl, attr, KIND, default, tags)
// KIND is BOOL (presence), INT (non-negative integer with a default), STR
// (string, missing value "") or MAP (name mapping only — the value handling
// lives in a dedicated case). `tags` is a bitmask; DOM_TAG_ANY means every
// element reflects it, as global attributes do.
// ----------------------------------------------------------------------
#define JS_DOM_TAGS(X) \
    X(INPUT, "input") X(BUTTON, "button") X(SELECT, "select") \
    X(TEXTAREA, "textarea") X(FORM, "form") X(DETAILS, "details") \
    X(FIELDSET, "fieldset") X(OPTION, "option") X(OPTGROUP, "optgroup") \
    X(CANVAS, "canvas") X(IMG, "img") X(SCRIPT, "script") X(IFRAME, "iframe") \
    X(EMBED, "embed") X(SOURCE, "source") X(TRACK, "track") X(AUDIO, "audio") \
    X(VIDEO, "video") X(A, "a") X(AREA, "area") X(LINK, "link") \
    X(BASE, "base") X(LABEL, "label") X(OUTPUT, "output") X(META, "meta") X(STYLE, "style") \
    X(SLOT, "slot")

enum {
#define JS_DOM_TAG_BIT_ENUM(name, text) DOM_TAG_##name##_INDEX,
    JS_DOM_TAGS(JS_DOM_TAG_BIT_ENUM)
#undef JS_DOM_TAG_BIT_ENUM
    DOM_TAG_COUNT
};
#define JS_DOM_TAG_BIT_CONST(name, text) \
    static const uint32_t DOM_TAG_##name = 1u << DOM_TAG_##name##_INDEX;
JS_DOM_TAGS(JS_DOM_TAG_BIT_CONST)
#undef JS_DOM_TAG_BIT_CONST
static const uint32_t DOM_TAG_ANY = 0xFFFFFFFFu;

static uint32_t dom_tag_bit(DomElement* elem) {
    if (!elem || !elem->tag_name()) return 0;
    if (dom_element_is_html_tag(elem, MARKUP_NAME_SLOT)) return DOM_TAG_SLOT;
#define JS_DOM_TAG_BIT_MATCH(name, text) \
    if (DOM_TAG_##name != DOM_TAG_SLOT && str_icmp_cstr(elem->tag_name(), text) == 0) return DOM_TAG_##name;
    JS_DOM_TAGS(JS_DOM_TAG_BIT_MATCH)
#undef JS_DOM_TAG_BIT_MATCH
    return 0;
}

// The IDL name and the content attribute name are the same by default. These
// are the names where HTML could not keep them equal: case folding, a hyphen
// that is illegal in an IDL identifier (`accept-charset`), a JS reserved word
// (`for`), and one legacy alias (`formEncoding` and `formEnctype` are two IDL
// names for one attribute). Every renamed name is listed here once whatever
// its value kind -- renaming is orthogonal to kind, and five BOOL rows and two
// INT rows are renamed too.
#define JS_DOM_IDL_ATTR_ALIASES(X) \
    X("readOnly",        "readonly") \
    X("noValidate",      "novalidate") \
    X("formNoValidate",  "formnovalidate") \
    X("defaultChecked",  "checked") \
    X("defaultSelected", "selected") \
    X("maxLength",       "maxlength") \
    X("minLength",       "minlength") \
    X("tabIndex",        "tabindex") \
    X("inputMode",       "inputmode") \
    X("enterKeyHint",    "enterkeyhint") \
    X("contentEditable", "contenteditable") \
    X("acceptCharset",   "accept-charset") \
    X("htmlFor",         "for") \
    X("formAction",      "formaction") \
    X("formMethod",      "formmethod") \
    X("formEnctype",     "formenctype") \
    X("formEncoding",    "formenctype") \
    X("formTarget",      "formtarget")

// What the value is, never what the name is. WRITE is a reflected attribute
// whose setter is the generic one but whose getter computes (a canonicalised
// keyword, a document-URL fallback, a normalised method) and so is written by
// hand below; the row still supplies the element gate the setter needs.
typedef enum JsDomReflectKind {
    JS_DOM_REFLECT_BOOL = 0,
    JS_DOM_REFLECT_INT,
    JS_DOM_REFLECT_STR,
    JS_DOM_REFLECT_WRITE,
} JsDomReflectKind;

// Rows are scanned in order, so a property reflected differently on two
// element types (input.size defaults to 20, select.size to 0) lists the more
// specific row first.
#define JS_DOM_REFLECTED_ATTRS(X) \
    X("disabled", "disabled", BOOL, 0, DOM_TAG_INPUT | DOM_TAG_BUTTON | DOM_TAG_SELECT | \
        DOM_TAG_TEXTAREA | DOM_TAG_FIELDSET | DOM_TAG_OPTION | DOM_TAG_OPTGROUP | DOM_TAG_LINK) \
    X("required", "required", BOOL, 0, DOM_TAG_INPUT | DOM_TAG_SELECT | DOM_TAG_TEXTAREA) \
    X("multiple", "multiple", BOOL, 0, DOM_TAG_INPUT | DOM_TAG_SELECT) \
    X("readOnly", "readonly", BOOL, 0, DOM_TAG_INPUT | DOM_TAG_TEXTAREA) \
    X("readonly", "readonly", BOOL, 0, DOM_TAG_INPUT | DOM_TAG_TEXTAREA) \
    X("noValidate", "novalidate", BOOL, 0, DOM_TAG_FORM) \
    X("formNoValidate", "formnovalidate", BOOL, 0, DOM_TAG_INPUT | DOM_TAG_BUTTON) \
    X("noModule", "nomodule", BOOL, 0, DOM_TAG_SCRIPT) \
    X("defer", "defer", BOOL, 0, DOM_TAG_SCRIPT) \
    X("async", "async", BOOL, 0, DOM_TAG_SCRIPT) \
    X("autofocus", "autofocus", BOOL, 0, DOM_TAG_ANY) \
    X("open", "open", BOOL, 0, DOM_TAG_DETAILS) \
    X("defaultChecked", "checked", BOOL, 0, DOM_TAG_INPUT) \
    X("defaultSelected", "selected", BOOL, 0, DOM_TAG_OPTION) \
    X("maxLength", "maxlength", INT, -1, DOM_TAG_INPUT | DOM_TAG_TEXTAREA) \
    X("minLength", "minlength", INT, 0, DOM_TAG_INPUT | DOM_TAG_TEXTAREA) \
    X("size", "size", INT, 20, DOM_TAG_INPUT) \
    X("width", "width", INT, 0, DOM_TAG_INPUT) \
    X("height", "height", INT, 0, DOM_TAG_INPUT) \
    X("width", "width", INT, 300, DOM_TAG_CANVAS) \
    X("height", "height", INT, 150, DOM_TAG_CANVAS) \
    X("width", "width", INT, 0, DOM_TAG_IMG) \
    X("height", "height", INT, 0, DOM_TAG_IMG) \
    X("size", "size", INT, 0, DOM_TAG_SELECT) \
    X("rows", "rows", INT, 2, DOM_TAG_TEXTAREA) \
    X("cols", "cols", INT, 20, DOM_TAG_TEXTAREA) \
    X("src", "src", STR, 0, DOM_TAG_IMG | DOM_TAG_SCRIPT | DOM_TAG_IFRAME | DOM_TAG_EMBED | \
        DOM_TAG_SOURCE | DOM_TAG_TRACK | DOM_TAG_AUDIO | DOM_TAG_VIDEO | DOM_TAG_INPUT) \
    X("type", "type", STR, 0, DOM_TAG_SCRIPT) \
    X("href", "href", STR, 0, DOM_TAG_A | DOM_TAG_AREA | DOM_TAG_LINK | DOM_TAG_BASE) \
    /* stylesheet discovery reads the reflected content attribute. */ \
    X("rel", "rel", STR, 0, DOM_TAG_A | DOM_TAG_AREA | DOM_TAG_LINK) \
    X("media", "media", STR, 0, DOM_TAG_LINK | DOM_TAG_STYLE) \
    X("name", "name", STR, 0, DOM_TAG_SLOT) \
    X("value", "value", STR, 0, DOM_TAG_BUTTON) \
    X("alt", "alt", STR, 0, DOM_TAG_IMG) \
    X("dir", "dir", STR, 0, DOM_TAG_ANY) \
    X("lang", "lang", STR, 0, DOM_TAG_ANY) \
    X("width", "width", STR, 0, DOM_TAG_IFRAME) \
    X("height", "height", STR, 0, DOM_TAG_IFRAME) \
    X("httpEquiv", "http-equiv", STR, 0, DOM_TAG_META) \
    X("content", "content", STR, 0, DOM_TAG_META) \
    X("acceptCharset", "accept-charset", STR, 0, DOM_TAG_FORM) \
    X("action", "action", WRITE, 0, DOM_TAG_FORM) \
    X("method", "method", WRITE, 0, DOM_TAG_FORM) \
    X("enctype", "enctype", WRITE, 0, DOM_TAG_FORM) \
    X("encoding", "enctype", WRITE, 0, DOM_TAG_FORM) \
    X("target", "target", WRITE, 0, DOM_TAG_FORM) \
    X("htmlFor", "for", STR, 0, DOM_TAG_LABEL | DOM_TAG_OUTPUT) \
    X("formTarget", "formtarget", STR, 0, DOM_TAG_INPUT | DOM_TAG_BUTTON) \
    X("inputMode", "inputmode", WRITE, 0, DOM_TAG_ANY) \
    X("enterKeyHint", "enterkeyhint", WRITE, 0, DOM_TAG_ANY) \
    X("formAction", "formaction", WRITE, 0, DOM_TAG_INPUT | DOM_TAG_BUTTON) \
    X("formMethod", "formmethod", WRITE, 0, DOM_TAG_INPUT | DOM_TAG_BUTTON) \
    X("formEnctype", "formenctype", WRITE, 0, DOM_TAG_INPUT | DOM_TAG_BUTTON) \
    X("formEncoding", "formenctype", WRITE, 0, DOM_TAG_INPUT | DOM_TAG_BUTTON)

typedef struct JsDomReflectSpec {
    const char* idl;
    const char* attr;
    JsDomReflectKind kind;
    int default_value;
    uint32_t tags;
} JsDomReflectSpec;

static const JsDomReflectSpec k_dom_reflected_attrs[] = {
#define JS_DOM_REFLECT_ROW(idl, attr, kind, dflt, tags) \
    { idl, attr, JS_DOM_REFLECT_##kind, dflt, tags },
    JS_DOM_REFLECTED_ATTRS(JS_DOM_REFLECT_ROW)
#undef JS_DOM_REFLECT_ROW
};

// First row whose IDL name and element type both match, or NULL.
static const JsDomReflectSpec* dom_reflect_spec(DomElement* elem,
                                                   const char* prop,
                                                   JsDomReflectKind kind) {
    if (!elem || !prop) return NULL;
    uint32_t tag = dom_tag_bit(elem);
    for (size_t i = 0; i < sizeof(k_dom_reflected_attrs) / sizeof(k_dom_reflected_attrs[0]); i++) {
        const JsDomReflectSpec* spec = &k_dom_reflected_attrs[i];
        // Global attributes must also match ordinary tags omitted from the
        // element-specific bit table, such as div and section.
        if (spec->kind != kind ||
            (spec->tags != DOM_TAG_ANY && (spec->tags & tag) == 0)) continue;
        if (strcmp(spec->idl, prop) == 0) return spec;
    }
    return NULL;
}

// IDL-name → HTML-attribute-name mapping, independent of element type and of
// value kind. Returns nullptr when the names are the same, which is the normal
// case -- the caller then uses `prop` verbatim.
static const char* _idl_to_attr_name(const char* prop) {
    if (!prop) return nullptr;
#define JS_DOM_IDL_ALIAS_MATCH(idl, attr) if (strcmp(prop, idl) == 0) return attr;
    JS_DOM_IDL_ATTR_ALIASES(JS_DOM_IDL_ALIAS_MATCH)
#undef JS_DOM_IDL_ALIAS_MATCH
    return nullptr;
}

// True if `prop` reflects a HTML boolean attribute on the given element.
// Per HTML spec, IDL boolean reflection setters do ToBoolean coercion:
// truthy → set attribute (empty value), falsy → remove attribute.
static bool _is_bool_reflected(DomElement* elem, const char* prop) {
    return dom_reflect_spec(elem, prop, JS_DOM_REFLECT_BOOL) != NULL;
}

// True if `prop` reflects a non-negative-integer-with-default attribute.
// Sets *attr_name to the HTML attribute name and *default_val to the
// IDL default returned when attribute is missing or invalid.
static bool _is_int_reflected(DomElement* elem, const char* prop,
                              const char** attr_name, int* default_val) {
    if (!attr_name || !default_val) return false;
    const JsDomReflectSpec* spec = dom_reflect_spec(elem, prop, JS_DOM_REFLECT_INT);
    if (!spec) return false;
    *attr_name = spec->attr;
    *default_val = spec->default_value;
    return true;
}

// True if `prop` reflects a string-valued content attribute whose missing
// value is the empty string in the DOM IDL layer.
//
// HTMLIFrameElement width/height are here rather than in the integer group:
// they reflect as strings, and keeping them reflected makes IDL writes
// trigger cascade invalidation instead of becoming inert JS expandos.
static bool _is_string_reflected(DomElement* elem, const char* prop,
                                 const char** attr_name) {
    if (!attr_name) return false;
    const JsDomReflectSpec* spec = dom_reflect_spec(elem, prop, JS_DOM_REFLECT_STR);
    if (!spec) return false;
    *attr_name = spec->attr;
    return true;
}

// C0.5: the setter applied the _idl_to_attr_name() mapping on any element, so
// e.g. `div.htmlFor = 'x'` wrote a `for` content attribute that the getter —
// which gates every one of these pairs by tag — then refused to read back, and
// `div.readOnly = true` wrote `readonly=""` instead of storing an expando.
// The table gates the write on the same element/property pairs the getter
// accepts. WRITE rows take the generic string setter and a hand-written getter.
static bool _is_write_reflected(DomElement* elem, const char* prop,
                                const char** attr_name) {
    const JsDomReflectSpec* spec = dom_reflect_spec(elem, prop, JS_DOM_REFLECT_WRITE);
    if (!spec || !attr_name) return false;
    *attr_name = spec->attr;
    return true;
}

// Returns the lowercased input `formmethod` value or "get" default.
static const char* _normalise_method(const char* v) {
    if (v) {
        if (str_icmp_cstr(v, "post") == 0) return "post";
        if (str_icmp_cstr(v, "dialog") == 0) return "dialog";
    }
    return "get";
}

const char* dom_form_submission_method(DomElement* form, DomElement* submitter) {
    const char* method = submitter ? submitter->get_attribute("formmethod") : nullptr;
    return _normalise_method(method ? method : form ? form->get_attribute("method") : nullptr);
}

static const char* _normalise_enctype(const char* v) {
    if (v) {
        if (str_icmp_cstr(v, "multipart/form-data") == 0) return "multipart/form-data";
        if (str_icmp_cstr(v, "text/plain") == 0) return "text/plain";
    }
    return "application/x-www-form-urlencoded";
}

// ----------------------------------------------------------------------
// F-1: Form-listed-element collection helpers
// ----------------------------------------------------------------------
// HTML §4.10.3 "form-associated elements" listed predicate. Excludes
// <input type=image> from `form.elements` (per spec note for the elements
// IDL attribute) but `<fieldset>` is included.
static bool _is_listed_form_control(DomElement* e) {
    if (!e || !e->tag_name()) return false;
    const char* t = e->tag_name();
    if (str_icmp_cstr(t, "input") == 0) {
        const char* it = radiant_form_control_type(e);
        return strcmp(it, "image") != 0;
    }
    return str_icmp_cstr(t, "button") == 0 ||
           str_icmp_cstr(t, "select") == 0 ||
           str_icmp_cstr(t, "textarea") == 0 ||
           str_icmp_cstr(t, "fieldset") == 0 ||
           str_icmp_cstr(t, "object") == 0 ||
           str_icmp_cstr(t, "output") == 0;
}

// Walk a subtree and append each listed control to `arr` (in tree order).
// Uses iterative-but-recursive traversal — safe given our shallow form trees.
static void _collect_form_related_rec(DomNode* node, Item arr, bool controls) {
    while (node) {
        if (node->is_element()) {
            DomElement* elem = node->as_element();
            bool selected = controls
                ? _is_listed_form_control(elem)
                : (elem->tag_name() && str_icmp_cstr(elem->tag_name(), "form") == 0);
            if (selected) {
                js_array_push(arr, dom_wrap_element(elem));
            }
            _collect_form_related_rec(elem->first_child, arr, controls);
        }
        node = node->next_sibling;
    }
}
JS_FORWARD_STATIC_VOID( _collect_form_controls_rec, (DomNode* node, Item arr), _collect_form_related_rec, (node, arr, true))

extern "C" int radiant_dom_anchor_hash_get(Item receiver, Item* out);



static DomElement* dom_template_contents(DomElement* template_elem) {
    if (DomElement* existing = template_elem->template_contents()) return existing;
    DomElement* fragment = dom_attach_template_contents(template_elem);
    if (!fragment) return nullptr;

    // The normal move handles element and text backing. Comment insertion can
    // use a DOM-only link, so drop its old backing entry explicitly.
    while (DomNode* child = template_elem->first_child) {
        if (child->is_comment() && !dom_remove_backed_child(template_elem, child)) return nullptr;
        if (!dom_parser_move_child(fragment, child)) return nullptr;
    }
    return fragment;
}

static bool dom_get_textlike_property(DomNode* node, Item elem_item,
        Item prop_name, const char* prop,
        int64_t length, int64_t node_type, const char* node_name,
        bool is_text, Item* result) {
    if (strcmp(prop, "data") == 0 || strcmp(prop, "nodeValue") == 0 ||
            strcmp(prop, "textContent") == 0) {
        *result = is_text ? dom_text_data_item(node->as_text()) : dom_core_node_value(elem_item);
        return true;
    }
    if (strcmp(prop, "length") == 0) {
        *result = (Item){.item = i2it(length)};
        return true;
    }
    // The node-kind rules for these three live in the core rows; node_type and
    // node_name stay parameters because the split_text path builds a textlike
    // view before the node is linked.
    if (strcmp(prop, "nodeType") == 0) {
        *result = (Item){.item = i2it(node_type)};
        return true;
    }
    if (strcmp(prop, "nodeName") == 0) {
        *result = js_name_item(node_name);
        return true;
    }
    if (strcmp(prop, "parentNode") == 0) {
        *result = dom_core_parent_node(elem_item);
        return true;
    }
    if (strcmp(prop, "parentElement") == 0) {
        *result = dom_fp_parent_element(elem_item);
        return true;
    }
    if (strcmp(prop, "isConnected") == 0) {
        *result = (Item){.item = b2it(dom_node_is_connected(node))};
        return true;
    }
    if (strcmp(prop, "nextSibling") == 0) {
        *result = dom_core_next_sibling(elem_item);
        return true;
    }
    // NonDocumentTypeChildNode is implemented by CharacterData as well as by
    // Element (DOM §4.2.8), so a Text or Comment node has these two. They were
    // missing here, so every text node answered `undefined` for them -- through
    // BOTH doors, script and JS -- rather than the neighbouring element. Found
    // by the ES43 traversal oracle, which walks the real sibling chain and so
    // disagreed with the property on all 15 text nodes of a small document.
    if (strcmp(prop, "nextElementSibling") == 0) {
        *result = dom_fp_next_element_sibling(elem_item);
        return true;
    }
    if (strcmp(prop, "previousElementSibling") == 0) {
        *result = dom_fp_previous_element_sibling(elem_item);
        return true;
    }
    if (strcmp(prop, "previousSibling") == 0) {
        *result = dom_core_previous_sibling(elem_item);
        return true;
    }
    if (strcmp(prop, "childNodes") == 0) {
        *result = dom_fp_child_nodes(elem_item);
        return true;
    }
    if (strcmp(prop, "firstChild") == 0) {
        *result = dom_core_first_child(elem_item);
        return true;
    }
    if (strcmp(prop, "lastChild") == 0) {
        *result = dom_core_last_child(elem_item);
        return true;
    }
    if (strcmp(prop, "ownerDocument") == 0) {
        *result = dom_owner_document_from_node(node);
        return true;
    }
    if (is_text) {
        JsTextDataOperation operation;
        int arity;
        if (strcmp(prop, "replaceData") == 0) {
            operation = JS_TEXT_DATA_REPLACE; arity = 3;
        } else if (strcmp(prop, "insertData") == 0) {
            operation = JS_TEXT_DATA_INSERT; arity = 2;
        } else if (strcmp(prop, "appendData") == 0) {
            operation = JS_TEXT_DATA_APPEND; arity = 1;
        } else if (strcmp(prop, "deleteData") == 0) {
            operation = JS_TEXT_DATA_DELETE; arity = 2;
        } else if (strcmp(prop, "substringData") == 0) {
            operation = JS_TEXT_DATA_SUBSTRING; arity = 2;
        } else if (strcmp(prop, "splitText") == 0) {
            operation = JS_TEXT_DATA_SPLIT; arity = 1;
        } else {
            operation = JS_TEXT_DATA_APPEND; arity = 0;
        }
        if (arity > 0) {
            *result = js_bind_function(js_new_native_payload_function(
                js_text_data_body, operation, arity), elem_item, NULL, 0);
            return true;
        }
    }
    return expando_get_property(node, prop_name, result);
}

// ---------------------------------------------------------------------------
// The node-link core rows.
//
// These eight are the mechanism every other DOM operation composes over, and
// each of their bodies used to be `dom_prop_get(n, "camelCaseName")` in
// dom_core.cpp -- a re-entry into the property protocol below, paying
// fn_to_cstr plus a bsearch over 152 property names plus the linear chain, per
// link followed. They read the engine link directly instead. The property arms
// further down delegate here rather than the reverse, so both doors keep one
// implementation (ES38) and the node-kind rules live in one place.
// ---------------------------------------------------------------------------

// Every node kind shares the wrapper, so one helper covers element, text and
// comment links; a missing link is null, never undefined (DOM 4.4).
static Item dom_node_link_item(DomNode* node) {
    return node ? dom_wrap_element((void*)node) : ItemNull;
}

extern "C" Item dom_core_node_type(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node) return ItemNull;
    if (node->is_element()) {
        DomElement* elem = node->as_element();
        // "#document" and "#document-fragment" reuse DomElement storage, so
        // without these a walk that reached one would report node type 1 where
        // the spec says 9 and 11 (ESO93).
        if (_is_tag(elem, "#document-fragment")) return (Item){.item = i2it(11)};
        if (_is_tag(elem, "#document")) return (Item){.item = i2it(9)};
    }
    // DomNodeType carries the spec's own numbering, including DOCTYPE as 10.
    return (Item){.item = i2it((int64_t)node->node_type)};
}

extern "C" bool dom_is_element(Item item) {
    // document/fragment wrappers share element storage but are not Element receivers.
    Item kind = dom_core_node_type(item);
    return get_type_id(kind) == LMD_TYPE_INT && it2i(kind) == 1;
}

static Item dom_doctype_property(DomComment* doctype, const char* property) {
    ElementReader reader(doctype->native_element);
    const char* value = reader.get_attr_string(property);
    if (!value && strcmp(property, "name") == 0) value = doctype->content;
    return js_name_item(value ? value : "");
}

extern "C" Item dom_core_node_name(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node) return ItemNull;
    if (DomAttr* attribute = node->as_attribute()) return js_name_item(attribute->qualified_name);
    if (node->is_text()) return js_name_item("#text");
    if (node->node_type == DOM_NODE_DOCTYPE) return dom_doctype_property(node->as_comment(), "name");
    if (!node->is_element()) return js_name_item("#comment");
    DomElement* elem = node->as_element();
    // "#document", "#document-fragment" and friends are spec-fixed names, not
    // tag names: uppercasing them yields "#DOCUMENT", which no DOM exposes
    // (ESO93).
    if (elem->tag_name() && elem->tag_name()[0] == '#') return js_name_item(elem->tag_name());
    // only HTML-namespace elements in an HTML document have uppercase qualified names.
    if (elem->doc && !elem->doc->xml_document && dom_html_element_receiver(n))
        return (Item){.item = s2it(uppercase_tag_name(elem->tag_name()))};
    return js_name_item(elem->tag_name());
}

extern "C" Item dom_core_node_value(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node) return ItemNull;
    if (node->node_type == DOM_NODE_DOCTYPE) return ItemNull;
    if (DomAttr* attribute = node->as_attribute()) return dom_attribute_data_item(attribute);
    if (node->is_text()) return dom_text_data_item(node->as_text());
    if (node->is_comment()) return dom_comment_data_item(node->as_comment());
    return ItemNull;  // Element.nodeValue is null, not the element's text
}

extern "C" Item dom_core_parent_node(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    // The document-element case (its parent is the Document, which owns no
    // DomNode link) lives in the shared helper; do not re-derive it here.
    return node ? dom_parent_node_or_null(node) : ItemNull;
}

extern "C" Item dom_core_lookup_namespace_uri(Item n, Item prefix) {
    RootFrame roots(2);
    Rooted<Item> receiver(roots, n), key(roots, prefix);
    if (key.get().item != ITEM_NULL && !is_js_undefined(key.get())) {
        key.set(js_to_string(key.get()));
        JS_RETURN_IF_ERROR(key.get());
    }
    DomNode* node = (DomNode*)dom_unwrap_element(receiver.get());
    DomElement* element = nullptr;
    if (DomAttr* attribute = node ? node->as_attribute() : nullptr) {
        element = attribute->owner_element;
    } else if (node && node->is_element()) {
        element = node->as_element();
        // Document locates through its document element; fragments never cross to their host.
        if (_is_tag(element, "#document")) element = element->doc ? element->doc->root.get() : nullptr;
    } else if (node && node->node_type != DOM_NODE_DOCTYPE) {
        element = node->parent ? node->parent->as_element() : nullptr;
    }
    const char* tag_name = element ? element->tag_name() : nullptr;
    if (!element || (tag_name && tag_name[0] == '#')) return ItemNull;
    const char* name = key.get().item == ITEM_NULL || is_js_undefined(key.get())
        ? nullptr : fn_to_cstr(key.get());
    const char* uri = dom_element_lookup_namespace_uri(element, name);
    return uri ? js_name_item(uri) : ItemNull;
}

static Item dom_optional_dictionary_boolean(Item options, const char* key) {
    if (options.item == ITEM_NULL || is_js_undefined(options)) return (Item){.item = ITEM_FALSE};
    if (!js_is_object_value(options)) return dom_raise_type_error("DOM options must be an object");
    Item value = dom_realm_get_cstr(options, key);
    return item_is_error(value) ? value : (Item){.item = b2it(js_is_truthy(value))};
}

extern "C" Item dom_core_get_root_node(Item n, Item options) {
    RootFrame roots(2);
    Rooted<Item> receiver(roots, n), dictionary(roots, options);
    Item composed = dom_optional_dictionary_boolean(dictionary.get(), "composed");
    if (item_is_error(composed)) return composed;
    DomNode* node = (DomNode*)dom_unwrap_element(receiver.get());
    if (!node) return receiver.get();
    auto parent = js_is_truthy(composed) ?
        static_cast<DomNode* (*)(DomNode*)>(dom_shadow_including_parent) : dom_source_parent;
    DomNode* root = node;
    while (DomNode* ancestor = parent(root)) root = ancestor;
    // Radiant's document element omits its Document parent in native storage.
    DomElement* element = root->as_element();
    if (element && element->doc && element->doc->root == element)
        return dom_parent_node_or_null(root);
    return root == node ? receiver.get() : dom_wrap_element(root);
}

extern "C" Item dom_core_first_child(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    // CharacterData has no children, so text and comment nodes answer null
    // without consulting the traversal rule.
    if (!node || !node->is_element()) return ItemNull;
    return dom_node_link_item(dom_first_script_visible_child(node->as_element()));
}

extern "C" Item dom_core_last_child(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node || !node->is_element()) return ItemNull;
    return dom_node_link_item(dom_last_script_visible_child(node->as_element()));
}

extern "C" Item dom_core_next_sibling(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    return node ? dom_node_link_item(dom_next_script_visible_sibling(node)) : ItemNull;
}

extern "C" Item dom_core_previous_sibling(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    return node ? dom_node_link_item(dom_prev_script_visible_sibling(node)) : ItemNull;
}

// ---------------------------------------------------------------------------
// The element-traversal rows (DERIVED, DOM_F_FASTPATH).
//
// Same story as the eight above: each body was `dom_prop_get(n, "camelCase")`,
// which made the declared *fast path* slower than the derivation it exists to
// accelerate. They walk the links directly now, so the flag states a fact.
// ---------------------------------------------------------------------------

// ParentNode and NonDocumentTypeChildNode share one element-skipping walk;
// only the starting link and the direction differ.
static Item dom_first_element_from(DomNode* start, bool forward) {
    for (DomNode* node = start; node;
         node = forward ? dom_next_script_visible_sibling(node)
                        : dom_prev_script_visible_sibling(node)) {
        if (node->is_element()) return dom_wrap_element(node->as_element());
    }
    return ItemNull;
}

extern "C" Item dom_fp_parent_element(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    return node ? dom_parent_element_or_null(node) : ItemNull;
}

extern "C" Item dom_fp_first_element_child(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    // ParentNode is Element-only, so CharacterData answers null rather than
    // walking a child list it does not have.
    if (!node || !node->is_element()) return ItemNull;
    return dom_first_element_from(dom_first_script_visible_child(node->as_element()), true);
}

extern "C" Item dom_fp_last_element_child(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node || !node->is_element()) return ItemNull;
    return dom_first_element_from(dom_last_script_visible_child(node->as_element()), false);
}

extern "C" Item dom_fp_next_element_sibling(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    // CharacterData implements NonDocumentTypeChildNode too (DOM 4.2.8), so
    // these two accept text and comment receivers.
    return node ? dom_first_element_from(dom_next_script_visible_sibling(node), true) : ItemNull;
}

extern "C" Item dom_fp_previous_element_sibling(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    return node ? dom_first_element_from(dom_prev_script_visible_sibling(node), false) : ItemNull;
}

extern "C" Item dom_fp_children(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node || !node->is_element()) return ItemNull;
    return dom_live_child_collection_bridge(node->as_element(), true);
}

extern "C" Item dom_fp_child_nodes(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    // CharacterData has an (empty) childNodes list, so text and comment nodes
    // get the same live VArray rather than null.
    return node ? dom_live_child_collection_bridge((void*)node, false) : ItemNull;
}

// The serialization rows. Same inversion again: each was a `dom_prop_get`
// re-entry, so `dom.text_content(n)` walked the property chain to reach a
// recursive walk that lives three lines away.
static Item dom_serialized_item(StrBuf* sb) {
    String* result = heap_create_name(sb->str ? sb->str : "", sb->length);
    strbuf_free(sb);
    return (Item){.item = s2it(result)};
}

extern "C" Item dom_fp_text_content(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node) return ItemNull;
    if (node->node_type == DOM_NODE_DOCTYPE) return ItemNull;
    if (DomAttr* attribute = node->as_attribute()) return dom_attribute_data_item(attribute);
    // CharacterData.textContent is its own data verbatim -- including for a
    // generated pseudo node, which the descendant walk below skips.
    if (node->is_text()) return dom_text_data_item(node->as_text());
    if (node->is_comment()) return dom_comment_data_item(node->as_comment());
    StrBuf* sb = strbuf_new_cap(128);
    dom_collect_text_content(node, sb);
    return dom_serialized_item(sb);
}

extern "C" Item dom_fp_inner_html(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    // Serialization is an Element operation; CharacterData has no markup face.
    if (!node || !node->is_element()) return ItemNull;
    StrBuf* sb = strbuf_new_cap(256);
    collect_html_children(node->as_element(), sb, nullptr);
    return dom_serialized_item(sb);
}

Item dom_get_html(Item receiver, Item options, bool shadow) {
    JS_ROOTS(roots, owner, receiver, dictionary, options, sequence, make_js_undefined(),
        iterator, ItemNull, selected, ItemNull, kept_wrappers, ItemNull);
    DomNode* node = (DomNode*)dom_unwrap_element(owner.get());
    DomElement* element = node ? node->as_element() : nullptr;
    if (!element || (shadow ? !element->shadow_host_element() : !dom_is_element(owner.get())))
        return dom_raise_type_error(shadow ? "ShadowRoot receiver required" : "Element receiver required");
    Item serializable = dom_optional_dictionary_boolean(dictionary.get(), "serializableShadowRoots");
    JS_RETURN_IF_ERROR(serializable);
    DomShadowSerialization shadows;
    shadows.serializable = js_is_truthy(serializable);
    if (dictionary.get().item != ITEM_NULL && !is_js_undefined(dictionary.get())) {
        sequence.set(dom_realm_get_cstr(dictionary.get(), "shadowRoots"));
        JS_RETURN_IF_ERROR(sequence.get());
    }
    if (!is_js_undefined(sequence.get())) {
        if (!js_is_object_value(sequence.get())) return dom_raise_type_error("shadowRoots must be a sequence");
        iterator.set(js_get_iterator(sequence.get()));
        JS_RETURN_IF_ERROR(iterator.get());
        kept_wrappers.set(js_array_new(0));
        for (;;) {
            selected.set(js_iterator_step(iterator.get()));
            JS_RETURN_IF_ERROR(selected.get());
            if (selected.get().item == JS_ITER_DONE_SENTINEL) break;
            DomNode* value = (DomNode*)dom_unwrap_element(selected.get());
            DomElement* root = value ? value->as_element() : nullptr;
            if (!root || !root->shadow_host_element()) {
                js_iterator_close(iterator.get());
                return dom_raise_type_error("shadowRoots must contain ShadowRoot values");
            }
            JS_RETURN_IF_ERROR(js_array_push(kept_wrappers.get(), selected.get()));
            if (!shadows.explicit_roots.push_back(root)) return ItemError;
        }
    }
    StrBuf* buffer = strbuf_new_cap(256);
    if (!buffer) return ItemError;
    collect_html_children(element, buffer, &shadows);
    return dom_serialized_item(buffer);
}

extern "C" Item dom_fp_outer_html(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node || !node->is_element()) return ItemNull;
    StrBuf* sb = strbuf_new_cap(256);
    collect_inner_html(node, sb);
    return dom_serialized_item(sb);
}

static bool dom_is_root_scroll_target(const DomElement* elem) {
    return elem && elem->tag_name() &&
        (str_icmp_cstr(elem->tag_name(), "html") == 0 ||
         str_icmp_cstr(elem->tag_name(), "body") == 0);
}

static void dom_scroll_observed_position(DomElement* elem, float* x, float* y) {
    *x = 0.0f;
    *y = 0.0f;
    if (!elem) return;
    if (dom_is_root_scroll_target(elem) && elem->doc) {
        *x = elem->doc->pending_viewport_scroll_x;
        *y = elem->doc->pending_viewport_scroll_y;
        return;
    }
    if (elem->scroller && dom_engine_scroll_property(elem)->pane) {
        *x = dom_engine_scroll_property(elem)->pane->h_scroll_position;
        *y = dom_engine_scroll_property(elem)->pane->v_scroll_position;
        return;
    }
    if (elem->has_pending_element_scroll_x()) *x = elem->pending_scroll_x();
    if (elem->has_pending_element_scroll_y()) *y = elem->pending_scroll_y();
}

static Item dom_dispatch_queued_scroll(Item env_item) {
    JS_ENV_UNPACK(env, env_item);
    RootFrame roots(2);
    Rooted<Item> element_root(roots, env[0]);
    DomElement* elem = (DomElement*)dom_unwrap_element(element_root.get());
    if (!elem || !elem->scroll_event_pending()) {
        return make_js_undefined();
    }
    elem->set_scroll_event_pending(false);
    // CSSOM View queues one scroll event per target for a rendering update.
    // Two real changes can return to the original offset before that update.
    bool viewport_scroll = dom_is_root_scroll_target(elem);
    Rooted<Item> target_root(roots, viewport_scroll
        ? js_get_document_object_value() : element_root.get());
    Rooted<Item> event_root(roots, js_create_native_event("scroll", viewport_scroll, false));
    dom_dispatch_event(target_root.get(), event_root.get());
    // CSSOM View fires scrollend after an instant scroll settles; a scroll
    // handler that starts another scroll keeps this target pending instead.
    if (!elem->scroll_event_pending()) {
        event_root.set(js_create_native_event("scrollend", viewport_scroll, false));
        dom_dispatch_event(target_root.get(), event_root.get());
    }
    return make_js_undefined();
}

void dom_schedule_animation_frame(Item callback) {
    (void)js_requestAnimationFrame(callback);
}

static void dom_queue_scroll_event(DomElement* elem, float old_x, float old_y) {
    // Lambda-only documents have no JS realm to own the queued callback.
    if (!elem || !dom_realm_active() || elem->scroll_event_pending()) return;
    float x = 0.0f;
    float y = 0.0f;
    dom_scroll_observed_position(elem, &x, &y);
    if (x == old_x && y == old_y) return;
    elem->set_scroll_event_pending(true);
    RootFrame roots(1);
    Rooted<Item> target_root(roots, dom_wrap_element(elem));
    Item values[1] = {target_root.get()};
    js_schedule_native_env(dom_schedule_animation_frame,
        dom_dispatch_queued_scroll, 0, values, 1);
}

extern "C" void dom_notify_scroll_position_change(void* element,
                                                    float old_x, float old_y) {
    // Layout can apply scrollIntoView after the DOM setter returns; queue its
    // event from the same position-change path as scrollTop/scrollLeft.
    if (!dom_realm_active()) return;
    dom_queue_scroll_event((DomElement*)element, old_x, old_y);
}

extern "C" Item dom_get_property_impl(Item elem_item, Item prop_name) {
    // Range / Selection wrappers also live under the DOM resource carrier and route here.

    DomNode* node = (DomNode*)dom_unwrap_element(elem_item);
    const char* prop = fn_to_cstr(prop_name);
    JsDomPropId prop_id = dom_prop_id(prop);
    if (!node) {
        log_debug("dom_get_property: not a DOM node");
        return ItemNull;
    }

    if (!prop) return ItemNull;

    if (prop_id == JS_DOM_PROP_NODE_VALUE) return dom_core_node_value(elem_item);

    if (strcmp(prop, "baseURI") == 0) {
        // detached CharacterData/Attr ownership is retained by the native document registry.
        return dom_document_base_uri(dom_node_ancestor_document(node));
    }

    if (DomAttr* attribute = node->as_attribute()) {
        if (strcmp(prop, "name") == 0 || prop_id == JS_DOM_PROP_NODE_NAME)
            return js_name_item(attribute->qualified_name);
        if (prop_id == JS_DOM_PROP_LOCAL_NAME) return js_name_item(attribute->local_name);
        if (prop_id == JS_DOM_PROP_NAMESPACE_URI)
            return *attribute->namespace_uri ? js_name_item(attribute->namespace_uri) : ItemNull;
        if (prop_id == JS_DOM_PROP_PREFIX)
            return attribute->prefix ? js_name_item(attribute->prefix) : ItemNull;
        if (prop_id == JS_DOM_PROP_VALUE || prop_id == JS_DOM_PROP_NODE_VALUE ||
            prop_id == JS_DOM_PROP_TEXT_CONTENT) return dom_attribute_data_item(attribute);
        if (strcmp(prop, "ownerElement") == 0) return dom_node_link_item(attribute->owner_element);
        if (strcmp(prop, "specified") == 0) return (Item){.item = ITEM_TRUE};
        Item result = ItemNull;
        if (strcmp(prop, "data") != 0 && strcmp(prop, "length") != 0 &&
            dom_get_textlike_property(node, elem_item, prop_name, prop,
                0, DOM_NODE_ATTRIBUTE, attribute->qualified_name, false, &result))
            return result;
        return make_js_undefined();
    }

    // F-5: HTMLSelectElement indexed property access (numeric key).
    // `select[i]` returns options[i] or undefined for out-of-range.
    if (node->is_element()) {
        DomElement* sel_elem = node->as_element();
        if (sel_elem && _is_tag(sel_elem, "select")) {
            TypeId kt = get_type_id(prop_name);
            int64_t idx = -1;
            bool numeric = false;
            if (kt == LMD_TYPE_INT) { idx = it2i(prop_name); numeric = true; }
            else if (kt == LMD_TYPE_INT64) { idx = it2l(prop_name); numeric = true; }
            else if (kt == LMD_TYPE_FLOAT) {
                // JS numeric property keys now arrive as boxed Number values;
                // integral floats still denote HTMLSelectElement option indices.
                double d = it2d(prop_name);
                if (isfinite(d) && d >= 0.0 && d == floor(d)) {
                    idx = (int64_t)d;
                    numeric = true;
                }
            }
            else if ((prop[0] >= '0' && prop[0] <= '9')) {
                char* ep = nullptr; long n = strtol(prop, &ep, 10);
                if (ep && *ep == '\0' && n >= 0) { idx = n; numeric = true; }
            }
            if (numeric) {
                Item arr = js_array_new(0);
                _collect_options(sel_elem, arr);
                if (idx >= 0 && idx < js_array_length(arr)) {
                    return js_elements_get_int(arr, idx);
                }
                return make_js_undefined();
            }
        }
    }

    if (node->is_text()) {
        DomText* text_node = node->as_text();
        Item result = ItemNull;
        if (dom_get_textlike_property(node, elem_item, prop_name, prop,
                dom_text_utf16_length(text_node), 3,
                "#text", true, &result)) return result;
        log_debug("dom_get_property: unknown text node property '%s'", prop);
        return make_js_undefined();
    }

    if (node->is_comment()) {
        DomComment* comment_node = node->as_comment();
        if (node->node_type == DOM_NODE_DOCTYPE) {
            // a doctype shares comment storage, but its name/identifiers are not CharacterData.
            if (strcmp(prop, "name") == 0 || strcmp(prop, "publicId") == 0 ||
                strcmp(prop, "systemId") == 0) return dom_doctype_property(comment_node, prop);
            if (prop_id == JS_DOM_PROP_NODE_NAME) return dom_doctype_property(comment_node, "name");
            if (prop_id == JS_DOM_PROP_NODE_VALUE || prop_id == JS_DOM_PROP_TEXT_CONTENT) return ItemNull;
        }
        Item result = ItemNull;
        if (dom_get_textlike_property(node, elem_item, prop_name, prop,
                utf8_to_utf16_length(comment_node->content, comment_node->length),
                comment_node->node_type, "#comment", false, &result)) return result;
        log_debug("dom_get_property: unknown comment node property '%s'", prop);
        return make_js_undefined();
    }

    // Element properties below — safe to cast
    DomElement* elem = node->as_element();
    if (prop[0] == 'o' && prop[1] == 'n' && dom_has_html_resource_event_property(elem, prop))
        return dom_event_handler_for_node(elem, prop + 2);
    if (!strcmp(prop, "labels") && (dom_element_is_html_tag(elem, MARKUP_NAME_INPUT) || radiant_is_labelable(elem)))
        return dom_label_property(elem, DomLabelProperty::labels);
    if ((!strcmp(prop, "control") || prop_id == JS_DOM_PROP_FORM) &&
        dom_element_is_html_tag(elem, MARKUP_NAME_LABEL))
        return dom_label_property(elem, prop_id == JS_DOM_PROP_FORM ? DomLabelProperty::form : DomLabelProperty::control);
    DomGaugeField gauge_field = dom_gauge_field(elem, prop);
    bool gauge_position = elem->tag() == MARKUP_NAME_PROGRESS && !strcmp(prop, "position");
    if (gauge_field || gauge_position) {
        HtmlGaugeValues gauge = {};
        if (radiant_html_gauge_values(elem, &gauge)) {
            return js_make_number(gauge_field ? gauge.*gauge_field : radiant_html_gauge_fraction(gauge));
        }
    }
    if (elem->tag_id == MARKUP_NAME_DIALOG && strcmp(prop, "returnValue") == 0) {
        return js_name_item(elem->rare_ext && elem->rare_ext->dialog_return_value
            ? elem->rare_ext->dialog_return_value.get() : "");
    }

    // The document node carries the Document's own properties as well as the
    // Node's. Before ESO101 these lived only on a separate proxy object served
    // off a global "current document", so a Lambda caller holding the document
    // -- from parent_node(documentElement) or ownerDocument -- could read none
    // of them, and the two doors disagreed about what a document even is.
    // Answering here, from the node's own doc, makes one object play both roles.
    if (elem->tag_name() && strcmp(elem->tag_name(), "#document") == 0) {
        Item as_document = dom_document_get_property_for(elem->doc, prop_name);
        if (get_type_id(as_document) != LMD_TYPE_UNDEFINED &&
                get_type_id(as_document) != LMD_TYPE_ERROR) {
            return as_document;
        }
    }
    if (!elem) {
        log_debug("dom_get_property: node is not an element for property '%s'", prop);
        return ItemNull;
    }

    if (const DomElementRef* aria_ref = dom_aria_ref_for_property(prop)) {
        return dom_aria_element_ref_get(elem, aria_ref);
    }

    if (dom_element_is_html_tag(elem, MARKUP_NAME_SCRIPT)) {
        if (!strcmp(prop, "async")) {
            bool force_async = !elem->rare_ext || (!elem->rare_ext->script_parser_inserted &&
                !elem->rare_ext->script_force_async_cleared);
            return {.item = (force_async || elem->has_attribute("async")) ? ITEM_TRUE : ITEM_FALSE};
        }
        // defer is a boolean even when the content attribute is absent.
        if (!strcmp(prop, "defer")) return Item{.item = b2it(elem->has_attribute("defer"))};
    }

    if (_is_tag(elem, "a") || _is_tag(elem, "area")) {
        if (prop_id == JS_DOM_PROP_HASH) {
            Item result = ItemNull;
            if (radiant_dom_anchor_hash_get(elem_item, &result)) return result;
        }
        if (prop_id == JS_DOM_PROP_HREF) {
            Item result = ItemNull;
            if (dom_engine_url_attribute_get(elem_item, &result, "href")) return result;
        }
    }

    // tagName and element nodeName share the document/namespace case policy.
    if (prop_id == JS_DOM_PROP_TAG_NAME) {
        return dom_core_node_name(elem_item);
    }

    // localName excludes the qualified XML prefix while preserving parsed name case.
    if (prop_id == JS_DOM_PROP_LOCAL_NAME) {
        return js_name_item(elem->local_name());
    }

    // html requires template contents to be exposed through a detached
    // DocumentFragment, so cloning does not clone the hidden template wrapper.
    if (prop_id == JS_DOM_PROP_CONTENT && dom_element_is_html_tag(elem, MARKUP_NAME_TEMPLATE)) {
        return dom_wrap_element(dom_template_contents(elem));
    }

    // namespaceURI. Prefer the URI recorded by createElementNS (kept as a
    // reserved internal attribute); otherwise HTML elements live in the XHTML
    // namespace. The direct createElementNS Document binding records this URI.
    if (prop_id == JS_DOM_PROP_NAMESPACE_URI) {
        const char* ns = dom_element_namespace_uri(elem);
        return ns && *ns ? js_name_item(ns) : ItemNull;
    }

    if (prop_id == JS_DOM_PROP_OWNER_SVGELEMENT) {
        if (!dom_element_is_svg(elem) || str_icmp_cstr(elem->tag_name(), "svg") == 0) {
            return ItemNull;
        }
        for (DomNode* current = elem->parent; current; current = current->parent) {
            if (!current->is_element()) continue;
            DomElement* ancestor = current->as_element();
            if (ancestor && ancestor->tag_name() && str_icmp_cstr(ancestor->tag_name(), "svg") == 0) {
                return dom_wrap_element(ancestor);
            }
        }
        return ItemNull;
    }

    if (prop_id == JS_DOM_PROP_PREFIX) {
        const char* local = elem->local_name();
        const char* colon = strchr(elem->tag_name(), ':');
        return colon && !strcmp(local, colon + 1)
            ? (Item){.item = s2it(heap_create_name(elem->tag_name(), colon - elem->tag_name()))} : ItemNull;
    }

    // iframe.contentDocument / contentWindow — lazy-create a foreign HTML
    // document that backs the iframe's browsing context. Cached per element
    // so identity comparisons (===) work.
    if ((view_is_document_frame(elem) || elem->tag() == MARKUP_NAME_OBJECT) &&
        (prop_id == JS_DOM_PROP_CONTENT_DOCUMENT || prop_id == JS_DOM_PROP_CONTENT_WINDOW)) {
        extern Item dom_iframe_get_content_document(DomElement* iframe);
        extern Item dom_iframe_get_content_window  (DomElement* iframe);
        if (prop_id == JS_DOM_PROP_CONTENT_DOCUMENT)
            return dom_iframe_get_content_document(elem);
        return dom_iframe_get_content_window(elem);
    }

    // id
    if (prop_id == JS_DOM_PROP_ID) {
        if (elem->id) return js_name_item(elem->id);
        StrView id = elem->get_attribute_view("id");
        return id.str ? dom_string_from_view(id) : js_name_item("");
    }

    // HTMLElement.slot reflects the content attribute and controls default
    // versus named-slot assignment in the Shadow DOM flattened tree.
    if (prop_id == JS_DOM_PROP_SLOT) {
        const char* slot_name = elem->get_attribute("slot");
        return js_name_item(slot_name ? slot_name : "");
    }

    if (dom_element_is_svg(elem) && prop_id == JS_DOM_PROP_TRANSFORM) {
        return dom_svg_get_transform_list(elem);
    }

    // SVGAnimatedString is distinct from HTML's string-valued className.
    // Keep baseVal live so SVG libraries changing it update the actual class
    // attribute used by selector matching and rendering.
    if (dom_element_is_svg(elem) && prop_id == JS_DOM_PROP_CLASS_NAME) {
        return dom_svg_get_animated_class_name(elem);
    }

    // className (space-joined class list)
    if (prop_id == JS_DOM_PROP_CLASS_NAME) {
        return js_classlist_value_item(elem);
    }

    if (prop_id == JS_DOM_PROP_CLASS_LIST) {
        // Nested member chains use the generic property path, so classList
        // must expose the same live owner-bound operations as the MIR fast path.
        return dom_get_token_list_wrapper(elem, elem_item, DOM_VARRAY_CLASS_LIST, "__classListWrapper");
    }

    if (prop_id == JS_DOM_PROP_PART)
        return dom_get_token_list_wrapper(elem, elem_item, DOM_VARRAY_PART_LIST, "__partListWrapper");

    if (prop_id == JS_DOM_PROP_REL_LIST &&
            (_is_tag(elem, "link") || _is_tag(elem, "a") || _is_tag(elem, "area"))) {
        return dom_get_token_list_wrapper(elem, elem_item, DOM_VARRAY_REL_LIST, "__relListWrapper");
    }

    // style — live CSSStyleDeclaration-like wrapper for inline style.
    if (prop_id == JS_DOM_PROP_STYLE) {
        return dom_get_inline_style_wrapper(elem);
    }

    // HTMLScriptElement.text reflects its inline source, including inert data scripts.
    if (prop_id == JS_DOM_PROP_TEXT && _is_tag(elem, "script")) {
        return dom_fp_text_content(elem_item);
    }

    // innerText reads rendered contents; detached/non-rendered elements use textContent.
    if (prop_id == JS_DOM_PROP_INNER_TEXT) {
        dom_ensure_geometry_snapshot(elem->doc);
        char* rendered = dom_engine_element_inner_text(elem);
        if (rendered) {
            Item result = js_name_item(rendered);
            mem_free(rendered);
            return result;
        }
    }
    if (prop_id == JS_DOM_PROP_TEXT_CONTENT || prop_id == JS_DOM_PROP_INNER_TEXT) {
        return dom_fp_text_content(elem_item);
    }

    // innerHTML / outerHTML (recursive HTML serialization)
    if (prop_id == JS_DOM_PROP_INNER_HTML) return dom_fp_inner_html(elem_item);
    if (prop_id == JS_DOM_PROP_OUTER_HTML) return dom_fp_outer_html(elem_item);

    // nodeType
    if (prop_id == JS_DOM_PROP_NODE_TYPE) return dom_core_node_type(elem_item);

    // childElementCount
    if (prop_id == JS_DOM_PROP_CHILD_ELEMENT_COUNT) {
        int count = 0;
        DomNode* child = dom_first_script_visible_child(elem);
        while (child) {
            if (child->is_element()) count++;
            child = dom_next_script_visible_sibling(child);
        }
        return (Item){.item = i2it((int64_t)count)};
    }

    // children (live element-only VArray)
    if (prop_id == JS_DOM_PROP_CHILDREN) return dom_fp_children(elem_item);

    // HTML table collections are live and preserve the table-row ordering
    // required by table sorting and filtering scripts.
    if (_is_tag(elem, "table")) {
        if (prop_id == JS_DOM_PROP_T_BODIES) {
            return dom_live_direct_tag_collection(elem, "tbody");
        }
        if (prop_id == JS_DOM_PROP_T_HEAD) return dom_table_first_section(elem, "thead");
        if (prop_id == JS_DOM_PROP_T_FOOT) return dom_table_first_section(elem, "tfoot");
        if (prop_id == JS_DOM_PROP_ROWS) {
            return dom_live_table_collection(elem, DOM_VARRAY_TABLE_ROWS);
        }
    }
    if ((_is_tag(elem, "thead") || _is_tag(elem, "tbody") || _is_tag(elem, "tfoot")) &&
            prop_id == JS_DOM_PROP_ROWS) {
        return dom_live_direct_tag_collection(elem, "tr");
    }
    if (_is_tag(elem, "tr") && prop_id == JS_DOM_PROP_CELLS) {
        return dom_live_table_collection(elem, DOM_VARRAY_TABLE_ROW_CELLS);
    }
    if (_is_tag(elem, "tr") && strcmp(prop, "insertCell") == 0) {
        return dom_realm_new_function(dom_table_row_insert_cell);
    }

    // parentElement
    if (prop_id == JS_DOM_PROP_PARENT_ELEMENT) return dom_fp_parent_element(elem_item);

    // parentNode (includes text nodes — returns any parent)
    if (prop_id == JS_DOM_PROP_PARENT_NODE) return dom_core_parent_node(elem_item);

    // isConnected — true iff the shadow-inclusive root is the Document.
    if (prop_id == JS_DOM_PROP_IS_CONNECTED) {
        return (Item){.item = b2it(dom_node_is_connected((DomNode*)elem) ? 1 : 0)};
    }

    // D9.5.5: attributes is a live NamedNodeMap VArray over native attributes.
    if (prop_id == JS_DOM_PROP_ATTRIBUTES) {
        return dom_attribute_collection_bridge(elem);
    }

    // ownerDocument — returns the document proxy for any element.
    // For elements owned by a foreign document, return that foreign-doc
    // wrapper (so identity tests like `el.ownerDocument === foreignDoc` hold).
    if (prop_id == JS_DOM_PROP_OWNER_DOCUMENT) {
        DomDocument* od = elem->doc;
        if (od && od != _js_current_document) {
            Item w = lookup_foreign_doc_wrapper(od);
            if (w.item != ITEM_NULL) return w;
        }
        if (dom_realm_active()) return js_get_document_object_value();
        // No realm, so no `document` global to hand back. The document node is
        // the realm-neutral spelling of the same thing, and unlike the proxy it
        // answers node properties and can be passed to create_node (ESO93).
        void* doc_node = od ? dom_get_or_create_doc_node(od) : nullptr;
        return doc_node ? dom_wrap_element(doc_node) : ItemNull;
    }

    // firstChild / lastChild / nextSibling / previousSibling (any node type)
    if (prop_id == JS_DOM_PROP_FIRST_CHILD) return dom_core_first_child(elem_item);
    if (prop_id == JS_DOM_PROP_LAST_CHILD) return dom_core_last_child(elem_item);
    if (prop_id == JS_DOM_PROP_NEXT_SIBLING) return dom_core_next_sibling(elem_item);
    if (prop_id == JS_DOM_PROP_PREVIOUS_SIBLING) return dom_core_previous_sibling(elem_item);

    // element traversal — the rows own the element-skipping walk
    if (prop_id == JS_DOM_PROP_FIRST_ELEMENT_CHILD) return dom_fp_first_element_child(elem_item);
    if (prop_id == JS_DOM_PROP_LAST_ELEMENT_CHILD) return dom_fp_last_element_child(elem_item);
    if (prop_id == JS_DOM_PROP_NEXT_ELEMENT_SIBLING) return dom_fp_next_element_sibling(elem_item);
    if (prop_id == JS_DOM_PROP_PREVIOUS_ELEMENT_SIBLING) return dom_fp_previous_element_sibling(elem_item);

    // childNodes (all children including text nodes)
    if (prop_id == JS_DOM_PROP_CHILD_NODES) return dom_fp_child_nodes(elem_item);

    if (_is_tag(elem, "img") &&
        (prop_id == JS_DOM_PROP_NATURAL_WIDTH || prop_id == JS_DOM_PROP_NATURAL_HEIGHT ||
         prop_id == JS_DOM_PROP_WIDTH || prop_id == JS_DOM_PROP_HEIGHT)) {
        int natural_width = 0;
        int natural_height = 0;
        // The decoder owns intrinsic image state; an unavailable image exposes zero.
        dom_engine_image_natural_size(elem, &natural_width, &natural_height);
        bool width = prop_id == JS_DOM_PROP_NATURAL_WIDTH || prop_id == JS_DOM_PROP_WIDTH;
        bool natural = prop_id == JS_DOM_PROP_NATURAL_WIDTH || prop_id == JS_DOM_PROP_NATURAL_HEIGHT;
        if (natural) return (Item){.item = i2it(width ? natural_width : natural_height)};
        if(dom_is_connected(elem)) dom_ensure_geometry_snapshot(elem->doc);
        int rendered_width=0,rendered_height=0;
        if(dom_engine_image_rendered_size(elem,&rendered_width,&rendered_height))
            return (Item){.item=i2it(width?rendered_width:rendered_height)};
        // detached loader images expose their declared or intrinsic dimensions before layout exists.
        const char* attribute = elem->get_attribute(width ? "width" : "height");
        if (attribute) {
            char* end = nullptr; unsigned long dimension = strtoul(attribute, &end, 10);
            return (Item){.item = i2it(end != attribute && dimension <= UINT32_MAX ? dimension : 0)};
        }
        return (Item){.item = i2it(width ? natural_width : natural_height)};
    }

    // =========================================================================
    // Layout dimension properties — return values from DomElement fields.
    // After layout_html_doc() these contain real pixel values; before layout
    // they are 0 (which matches current browser behaviour for scripts that
    // run before first paint).
    // =========================================================================

    // detached elements have no CSS box, including after retaining an old layout.
    if (dom_property_reads_box_geometry(prop_id) && !dom_is_connected(elem)) {
        return prop_id == JS_DOM_PROP_OFFSET_PARENT ? ItemNull : (Item){.item = i2it(0)};
    }

    // offsetWidth / offsetHeight — border box dimensions
    if (prop_id == JS_DOM_PROP_OFFSET_WIDTH) {
        return (Item){.item = i2it(dom_geometry_dimension(elem, true))};
    }
    if (prop_id == JS_DOM_PROP_OFFSET_HEIGHT) {
        return (Item){.item = i2it(dom_geometry_dimension(elem, false))};
    }

    // clientWidth / clientHeight — padding box in the element's CSS pixels.
    // Layout stores zoomed coordinates, so remove the effective zoom after
    // subtracting the zoomed border widths.
    if (prop_id == JS_DOM_PROP_CLIENT_WIDTH) {
        dom_ensure_geometry_snapshot(elem->doc);
        if (dom_is_root_scroll_target(elem) && _js_current_ui_context &&
            dom_has_committed_geometry_snapshot(elem->doc)) {
            // CSSOM View exposes the viewport, not the full html content box.
            return (Item){.item = i2it((int64_t)llroundf(
                _js_current_ui_context->viewport_width))};
        }
        float bw = 0;
        if (elem->bound && dom_engine_boundary_property(elem)->border) {
            bw = dom_engine_boundary_property(elem)->border->width.left + dom_engine_boundary_property(elem)->border->width.right;
        }
        float zoom = dom_engine_element_effective_zoom(elem);
        return (Item){.item = i2it((int64_t)llroundf(
            (elem->width - bw) / (zoom > 0.0f ? zoom : 1.0f)))};
    }
    if (prop_id == JS_DOM_PROP_CLIENT_HEIGHT) {
        dom_ensure_geometry_snapshot(elem->doc);
        if (dom_is_root_scroll_target(elem) && _js_current_ui_context &&
            dom_has_committed_geometry_snapshot(elem->doc)) {
            return (Item){.item = i2it((int64_t)llroundf(
                _js_current_ui_context->viewport_height))};
        }
        float bh = 0;
        if (elem->bound && dom_engine_boundary_property(elem)->border) {
            bh = dom_engine_boundary_property(elem)->border->width.top + dom_engine_boundary_property(elem)->border->width.bottom;
        }
        float zoom = dom_engine_element_effective_zoom(elem);
        return (Item){.item = i2it((int64_t)llroundf(
            (elem->height - bh) / (zoom > 0.0f ? zoom : 1.0f)))};
    }
    // CSSOM View §6: clientTop/clientLeft expose the border's start width.
    if (prop_id == JS_DOM_PROP_CLIENT_TOP) {
        return (Item){.item = i2it(dom_geometry_client_start_border(elem, true))};
    }
    if (prop_id == JS_DOM_PROP_CLIENT_LEFT) {
        return (Item){.item = i2it(dom_geometry_client_start_border(elem, false))};
    }

    // offsetTop / offsetLeft — position relative to offsetParent
    if (prop_id == JS_DOM_PROP_OFFSET_TOP) {
        dom_ensure_geometry_snapshot(elem->doc);
        if (_is_tag(elem, "body") || _is_tag(elem, "html"))
            return (Item){.item = i2it(0)};
        if (elem->doc && dom_has_committed_geometry_snapshot(elem->doc))
            return (Item){.item = i2it(dom_offset_coordinate(elem, false))};
        return (Item){.item = i2it((int64_t)elem->y)};
    }
    if (prop_id == JS_DOM_PROP_OFFSET_LEFT) {
        dom_ensure_geometry_snapshot(elem->doc);
        if (_is_tag(elem, "body") || _is_tag(elem, "html"))
            return (Item){.item = i2it(0)};
        if (elem->doc && dom_has_committed_geometry_snapshot(elem->doc))
            return (Item){.item = i2it(dom_offset_coordinate(elem, true))};
        if (elem->x == 0.0f) {
            int64_t synthetic_left = dom_synthetic_inline_offset_left(elem);
            if (synthetic_left > 0) {
                return (Item){.item = i2it(synthetic_left)};
            }
        }
        return (Item){.item = i2it((int64_t)elem->x)};
    }

    // offsetParent — nearest positioned ancestor (or body)
    if (prop_id == JS_DOM_PROP_OFFSET_PARENT) {
        dom_ensure_geometry_snapshot(elem->doc);
        DomElement* parent = dom_offset_parent_element(elem);
        return parent ? dom_wrap_element(parent) : ItemNull;
    }

    // scrollWidth / scrollHeight — total scrollable content size
    if (prop_id == JS_DOM_PROP_SCROLL_WIDTH) {
        dom_ensure_geometry_snapshot(elem->doc);
        // CSSOM View §6 includes descendant scrollable overflow, not merely
        // the element's in-flow content box (e.g. negative grid gutters).
        return (Item){.item = i2it((int64_t)dom_scrollable_extent(elem, true))};
    }
    if (prop_id == JS_DOM_PROP_SCROLL_HEIGHT) {
        dom_ensure_geometry_snapshot(elem->doc);
        return (Item){.item = i2it((int64_t)dom_scrollable_extent(elem, false))};
    }

    // scrollTop / scrollLeft — current scroll position
    if (prop_id == JS_DOM_PROP_SCROLL_TOP) {
        if (dom_is_root_scroll_target(elem) && elem->doc) {
            // Viewport writes defer range clamping to layout but remain
            // synchronously observable through the document's scroll root.
            return (Item){.item = i2it((int64_t)elem->doc->pending_viewport_scroll_y)};
        }
        if (elem->scroller && dom_engine_scroll_property(elem)->pane) {
            return (Item){.item = i2it((int64_t)dom_engine_scroll_property(elem)->pane->v_scroll_position)};
        }
        if (elem->has_pending_element_scroll_y()) {
            return (Item){.item = i2it((int64_t)elem->pending_scroll_y())};
        }
        return (Item){.item = i2it(0)};
    }
    if (prop_id == JS_DOM_PROP_SCROLL_LEFT) {
        if (dom_is_root_scroll_target(elem) && elem->doc) {
            return (Item){.item = i2it((int64_t)elem->doc->pending_viewport_scroll_x)};
        }
        if (elem->scroller && dom_engine_scroll_property(elem)->pane) {
            return (Item){.item = i2it((int64_t)dom_engine_scroll_property(elem)->pane->h_scroll_position)};
        }
        if (elem->has_pending_element_scroll_x()) {
            return (Item){.item = i2it((int64_t)elem->pending_scroll_x())};
        }
        return (Item){.item = i2it(0)};
    }

    // data (text node content) — check if the wrapped node is actually a DomText
    if (prop_id == JS_DOM_PROP_DATA) {
        DomNode* node = (DomNode*)elem;  // may be DomText wrapped as DomElement*
        if (node->is_text()) return dom_text_data_item(node->as_text());
        return ItemNull;
    }

    // nodeName — tag name for elements, "#text" for text nodes
    if (prop_id == JS_DOM_PROP_NODE_NAME) return dom_core_node_name(elem_item);

    // LinkStyle.sheet — associated CSSStyleSheet for <style> and stylesheet <link>.
    if (prop_id == JS_DOM_PROP_SHEET &&
        (_is_tag(elem, "style") || _is_tag(elem, "link"))) {
        return dom_cssom_get_element_sheet(elem_item);
    }
    if (prop_id == JS_DOM_PROP_DISABLED &&
        (_is_tag(elem, "style") || _is_tag(elem, "link"))) {
        if (_is_tag(elem, "link")) return (Item){.item = b2it(elem->has_attribute("disabled"))};
        Item sheet = dom_cssom_get_element_sheet(elem_item);
        Item disabled = dom_cssom_stylesheet_get_disabled(sheet);
        return disabled.item == ITEM_NULL ? (Item){.item = ITEM_FALSE} : disabled;
    }

    // ------------------------------------------------------------------
    // F-5: HTMLSelectElement / HTMLOptionElement IDL properties
    // ------------------------------------------------------------------
    if (prop_id == JS_DOM_PROP_OPTIONS && dom_element_is_html_tag(elem, MARKUP_NAME_DATALIST)) {
        return dom_cached_live_collection(elem, "__datalistOptions", DOM_VARRAY_DATALIST_OPTIONS,
                                            dom_html_collection_host_type());
    }
    if (elem->tag() == MARKUP_NAME_INPUT && !strcmp(prop, "list")) {
        DomElement* list = radiant_input_datalist(elem);
        return list ? dom_wrap_element(list) : ItemNull;
    }
    if (_is_tag(elem, "select")) {
        if (prop_id == JS_DOM_PROP_OPTIONS) {
            return dom_cached_live_collection(elem, "__options", DOM_VARRAY_SELECT_OPTIONS,
                                                dom_html_options_collection_host_type());
        }
        if (prop_id == JS_DOM_PROP_LENGTH) {
            return (Item){.item = i2it(_select_option_count_native(elem))};
        }
        if (prop_id == JS_DOM_PROP_SELECTED_OPTIONS) {
            return dom_cached_live_collection(elem, "__selectedOptions", DOM_VARRAY_SELECT_SELECTED_OPTIONS,
                                                dom_html_collection_host_type());
        }
        if (prop_id == JS_DOM_PROP_SELECTED_INDEX) {
            return (Item){.item = i2it(
                _select_effective_selected_index_native(elem))};
        }
        if (prop_id == JS_DOM_PROP_VALUE) {
            return dom_select_value_bridge(elem);
        }
        if (prop_id == JS_DOM_PROP_TYPE) {
            const char* t = elem->has_attribute("multiple")
                ? "select-multiple" : "select-one";
            return js_name_item(t);
        }
    }

    // HTMLOptionElement properties.
    if (_is_tag(elem, "option")) {
        if (prop_id == JS_DOM_PROP_VALUE || prop_id == JS_DOM_PROP_TEXT ||
            prop_id == JS_DOM_PROP_LABEL) {
            // label IDL: returns label attribute, falling back to text.
            if (prop_id == JS_DOM_PROP_LABEL) {
                StrView label = elem->get_attribute_view("label");
                if (label.length) return dom_string_from_view(label);
            }
            StrBuf* buffer = nullptr;
            Item result = dom_string_from_view(prop_id == JS_DOM_PROP_VALUE
                ? dom_option_value_view(elem, &buffer) : dom_option_text_view(elem, &buffer));
            strbuf_free(buffer);
            return result;
        }
        if (prop_id == JS_DOM_PROP_SELECTED) {
            if (_get_selectedness(elem)) return (Item){.item = b2it(true)};
            // Apply default-reset rule: in a non-multiple, size<=1 select
            // with no option having selectedness, the first non-disabled
            // direct-child option counts as selected.
            DomElement* sel = dom_select_option_owner(elem);
            if (!sel || _select_is_dirty(sel)) return (Item){.item = b2it(false)};
            if (sel->has_attribute("multiple")) return (Item){.item = b2it(false)};
            int size = 0;
            const char* sz = sel->get_attribute("size");
            if (sz) { char* ep = nullptr; long v = strtol(sz, &ep, 10); if (ep != sz && v > 0) size = (int)v; }
            if (size > 1) return (Item){.item = b2it(false)};
            // Walk options of sel; check none has selectedness; find first
            // non-disabled.
            Item arr = js_array_new(0);
            _collect_options(sel, arr);
            int64_t n = js_array_length(arr);
            int first_nd = -1;
            for (int64_t i = 0; i < n; i++) {
                DomElement* o = (DomElement*)dom_unwrap_element(js_elements_get_int(arr, i));
                if (!o) continue;
                if (_get_selectedness(o)) return (Item){.item = b2it(false)};
                if (first_nd < 0 && !o->has_attribute("disabled"))
                    first_nd = (int)i; // INT_CAST_OK: option index
            }
            if (first_nd < 0) return (Item){.item = b2it(false)};
            DomElement* first = (DomElement*)dom_unwrap_element(js_elements_get_int(arr, first_nd));
            return (Item){.item = b2it(first == elem)};
        }
        if (prop_id == JS_DOM_PROP_INDEX) {
            return (Item){.item = i2it(_option_index_in_select(elem))};
        }
        if (prop_id == JS_DOM_PROP_FORM) {
            DomElement* sel = dom_select_option_owner(elem);
            if (sel) {
                // Walk up to find the form
                for (DomNode* p = sel->parent; p; p = p->parent) {
                    if (p->is_element()) {
                        DomElement* pe = (DomElement*)p;
                        if (pe->tag_name() && str_icmp_cstr(pe->tag_name(), "form") == 0)
                            return dom_wrap_element(pe);
                    }
                }
            }
            return ItemNull;
        }
    }

    // ------------------------------------------------------------------
    // Boolean IDL attributes that must be returned as real booleans
    // (HTML form-control properties used by activation behavior).
    // ------------------------------------------------------------------
    if (prop_id == JS_DOM_PROP_CHECKED && _is_tag(elem, "input")) {
        return (Item){.item = b2it(_get_checkedness(elem))};
    }
    if (prop_id == JS_DOM_PROP_INDETERMINATE &&
        _is_tag(elem, "input") && strcmp(radiant_form_control_type(elem), "checkbox") == 0) {
        return (Item){.item = b2it(dom_get_indeterminate(elem))};
    }
    if (prop_id == JS_DOM_PROP_DISABLED &&
        (_is_tag(elem, "input") || _is_tag(elem, "button") ||
         _is_tag(elem, "select") || _is_tag(elem, "textarea") ||
         _is_tag(elem, "fieldset") || _is_tag(elem, "optgroup") ||
         _is_tag(elem, "option"))) {
        return (Item){.item = b2it(elem->has_attribute("disabled"))};
    }
    if (prop_id == JS_DOM_PROP_VALUE && _is_tag(elem, "input") && !tc_is_text_control_elem(elem)) {
        RadiantInputValueKind kind = (RadiantInputValueKind)
            dom_engine_input_value_kind(radiant_form_control_type(elem));
        if (dom_input_kind_has_range(kind)) {
            const char* live = dom_engine_input_live_value(elem);
            return js_name_item(live ? live : "");
        }
        const char* v = elem->get_attribute("value");
        return js_name_item(v ? v : "");
    }

    // ------------------------------------------------------------------
    // HTML form text-control (HTMLInputElement / HTMLTextAreaElement)
    // properties — must intercept BEFORE attribute fallback so .value
    // returns the live IDL value, not the static `value` attribute.
    // ------------------------------------------------------------------
    if (tc_is_text_control_elem(elem)) {
        if (prop_id == JS_DOM_PROP_VALUE) {
            tc_ensure_init(elem);
            FormControlProp* f = elem->form_storage();
            String* s = heap_strcpy(f->current_value ? f->current_value : (char*)"",
                                    (int64_t)f->current_value_len);
            return (Item){.item = s2it(s)};
        }
        if (prop_id == JS_DOM_PROP_DEFAULT_VALUE) {
            // <input>: getAttribute("value"); <textarea>: text content of children.
            if (elem->tag_name() && str_icmp_cstr(elem->tag_name(), "textarea") == 0) {
                return dom_text_content_item(elem);
            }
            const char* v = elem->get_attribute("value");
            return js_name_item(v ? v : "");
        }
        if (prop_id == JS_DOM_PROP_SELECTION_START) {
            tc_ensure_init(elem);
            uint32_t start = 0;
            DocState* state = elem->doc ? elem->doc->state : dom_current_state();
            form_control_get_selection(state, (View*)elem, &start, NULL, NULL);
            return (Item){.item = i2it((int64_t)start)};
        }
        if (prop_id == JS_DOM_PROP_SELECTION_END) {
            tc_ensure_init(elem);
            uint32_t end = 0;
            DocState* state = elem->doc ? elem->doc->state : dom_current_state();
            form_control_get_selection(state, (View*)elem, NULL, &end, NULL);
            return (Item){.item = i2it((int64_t)end)};
        }
        if (prop_id == JS_DOM_PROP_SELECTION_DIRECTION) {
            tc_ensure_init(elem);
            const char* d = "none";
            uint8_t direction = 0;
            DocState* state = elem->doc ? elem->doc->state : dom_current_state();
            form_control_get_selection(state, (View*)elem, NULL, NULL, &direction);
            if (direction == 1) d = "forward";
            else if (direction == 2) d = "backward";
            return js_name_item(d);
        }
        if (prop_id == JS_DOM_PROP_TEXT_LENGTH) {
            tc_ensure_init(elem);
            return (Item){.item = i2it((int64_t)elem->form_storage()->current_value_u16_len)};
        }
        if (prop_id == JS_DOM_PROP_SET_SELECTION_RANGE)
            return dom_realm_new_function(js_text_control_set_selection_range);
        if (prop_id == JS_DOM_PROP_SELECT)
            return dom_realm_new_function(js_text_control_select);
        if (prop_id == JS_DOM_PROP_SET_RANGE_TEXT)
            return dom_realm_new_function(js_text_control_set_range_text);
    }

    // ------------------------------------------------------------------
    // F-0: IDL attribute reflection for form elements
    // ------------------------------------------------------------------

    // F-1: HTMLFormElement.elements — snapshot array of listed form controls
    if (_is_tag(elem, "form") && prop_id == JS_DOM_PROP_ELEMENTS) {
        return dom_live_form_elements_bridge((void*)elem);
    }
    // F-1: HTMLFormElement.length → number of listed controls
    if (_is_tag(elem, "form") && prop_id == JS_DOM_PROP_LENGTH) {
        Item arr = js_array_new(0);
        _collect_form_controls_rec(elem->first_child, arr);
        return (Item){.item = i2it(js_array_length(arr))};
    }

    // Helper: read a non-negative integer attr; return default_val if absent/invalid
    auto _reflect_int_attr = [&](const char* attr_name, int default_val) -> int {
        const char* v = elem->get_attribute(attr_name);
        if (!v) return default_val;
        char* end = nullptr;
        long n = strtol(v, &end, 10);
        return (end != v && n >= 0) ? (int)n : default_val; // INT_CAST_OK: attribute integer value
    };

    // Boolean reflection: required, multiple, readOnly/readonly, noValidate
    if (prop_id == JS_DOM_PROP_REQUIRED &&
        (_is_tag(elem, "input") || _is_tag(elem, "select") || _is_tag(elem, "textarea"))) {
        return (Item){.item = b2it(elem->has_attribute("required"))};
    }
    if (prop_id == JS_DOM_PROP_MULTIPLE &&
        (_is_tag(elem, "input") || _is_tag(elem, "select"))) {
        return (Item){.item = b2it(elem->has_attribute("multiple"))};
    }
    if ((prop_id == JS_DOM_PROP_READ_ONLY || prop_id == JS_DOM_PROP_READONLY) &&
        (_is_tag(elem, "input") || _is_tag(elem, "textarea"))) {
        return (Item){.item = b2it(elem->has_attribute("readonly"))};
    }
    if (prop_id == JS_DOM_PROP_NO_VALIDATE && _is_tag(elem, "form")) {
        return (Item){.item = b2it(elem->has_attribute("novalidate"))};
    }
    if (prop_id == JS_DOM_PROP_OPEN &&
        (_is_tag(elem, "details") || dom_element_is_html_tag(elem, MARKUP_NAME_DIALOG))) {
        return (Item){.item = b2it(elem->has_attribute("open"))};
    }
    // Common form reflections keep their direct attribute lookup.
    if ((prop_id == JS_DOM_PROP_NAME &&
         (_is_tag(elem, "input") || _is_tag(elem, "button") || _is_tag(elem, "select") ||
          _is_tag(elem, "textarea") || _is_tag(elem, "form") || _is_tag(elem, "fieldset") ||
          _is_tag(elem, "output") || _is_tag(elem, "object"))) ||
        (prop_id == JS_DOM_PROP_PLACEHOLDER &&
         (_is_tag(elem, "input") || _is_tag(elem, "textarea"))) ||
        (prop_id == JS_DOM_PROP_AUTOCOMPLETE &&
         (_is_tag(elem, "form") || _is_tag(elem, "input") || _is_tag(elem, "select") ||
          _is_tag(elem, "textarea")))) {
        StrView reflected = elem->get_attribute_view(prop);
        return reflected.str ? dom_string_from_view(reflected) : js_name_item("");
    }
    // type for button (default "submit"; only valid values: "submit","reset","button")
    if (prop_id == JS_DOM_PROP_TYPE && _is_tag(elem, "button")) {
        return js_name_item(radiant_form_button_type(elem));
    }
    // pattern, min, max, step, accept (input only — simple string reflection)
    if (_is_tag(elem, "input") &&
        (prop_id == JS_DOM_PROP_PATTERN || prop_id == JS_DOM_PROP_MIN || prop_id == JS_DOM_PROP_MAX ||
         prop_id == JS_DOM_PROP_STEP || prop_id == JS_DOM_PROP_ACCEPT)) {
        StrView reflected = elem->get_attribute_view(prop);
        return reflected.str ? dom_string_from_view(reflected) : js_name_item("");
    }
    // HTMLFormElement: action, method, enctype/encoding, acceptCharset, target
    if (_is_tag(elem, "form")) {
        if (prop_id == JS_DOM_PROP_ACTION) {
            const char* v = elem->get_attribute("action");
            if (v && *v) return js_name_item(v);
            // Empty/missing action falls back to document URL per HTML spec.
            DomDocument* doc = elem->doc;
            const char* doc_url = "";
            if (doc && doc->url) {
                const char* href = url_get_href(doc->url);
                if (href) doc_url = href;
            }
            return js_name_item(doc_url);
        }
        if (prop_id == JS_DOM_PROP_TARGET) {
            const char* v = elem->get_attribute(prop);
            return js_name_item(v ? v : "");
        }
        if (prop_id == JS_DOM_PROP_METHOD) {
            const char* v = elem->get_attribute("method");
            return js_name_item(_normalise_method(v));
        }
        if (prop_id == JS_DOM_PROP_ENCTYPE || prop_id == JS_DOM_PROP_ENCODING) {
            const char* v = elem->get_attribute("enctype");
            return js_name_item(_normalise_enctype(v));
        }
    }
    // HTMLTextAreaElement: wrap (default "soft"), rows (default 2), cols (default 20)
    if (_is_tag(elem, "textarea")) {
        if (prop_id == JS_DOM_PROP_WRAP) {
            const char* v = elem->get_attribute("wrap");
            return js_name_item(v ? v : "soft");
        }
        if (prop_id == JS_DOM_PROP_ROWS) {
            return (Item){.item = i2it(_reflect_int_attr("rows", 2))};
        }
        if (prop_id == JS_DOM_PROP_COLS) {
            return (Item){.item = i2it(_reflect_int_attr("cols", 20))};
        }
        if (prop_id == JS_DOM_PROP_MAX_LENGTH) {
            const char* v = elem->get_attribute("maxlength");
            if (!v) return (Item){.item = i2it(-1)};
            char* end = nullptr; long n = strtol(v, &end, 10);
            return (Item){.item = i2it((end != v && n >= 0) ? n : -1)};
        }
        if (prop_id == JS_DOM_PROP_MIN_LENGTH) {
            return (Item){.item = i2it(_reflect_int_attr("minlength", 0))};
        }
    }
    // HTMLInputElement: maxLength (default -1), minLength (default 0), size (default 20)
    if (_is_tag(elem, "input")) {
        if (prop_id == JS_DOM_PROP_WIDTH) {
            return (Item){.item = i2it(_reflect_int_attr("width", 0))};
        }
        if (prop_id == JS_DOM_PROP_HEIGHT) {
            return (Item){.item = i2it(_reflect_int_attr("height", 0))};
        }
        if (prop_id == JS_DOM_PROP_MAX_LENGTH) {
            const char* v = elem->get_attribute("maxlength");
            if (!v) return (Item){.item = i2it(-1)};
            char* end = nullptr; long n = strtol(v, &end, 10);
            return (Item){.item = i2it((end != v && n >= 0) ? n : -1)};
        }
        if (prop_id == JS_DOM_PROP_MIN_LENGTH) {
            return (Item){.item = i2it(_reflect_int_attr("minlength", 0))};
        }
        if (prop_id == JS_DOM_PROP_SIZE) {
            return (Item){.item = i2it(_reflect_int_attr("size", 20))};
        }
    }
    if (_is_tag(elem, "canvas")) {
        if (prop_id == JS_DOM_PROP_WIDTH) {
            return (Item){.item = i2it(_reflect_int_attr("width", 300))};
        }
        if (prop_id == JS_DOM_PROP_HEIGHT) {
            return (Item){.item = i2it(_reflect_int_attr("height", 150))};
        }
    }
    // HTMLSelectElement: size (default 0 unless multiple, but 0 is spec default)
    if (_is_tag(elem, "select") && prop_id == JS_DOM_PROP_SIZE) {
        return (Item){.item = i2it(_reflect_int_attr("size", 0))};
    }
    const char* string_attr = nullptr;
    if (_is_string_reflected(elem, prop, &string_attr)) {
        Item url_value = ItemNull;
        if ((prop_id == JS_DOM_PROP_SRC || prop_id == JS_DOM_PROP_HREF) &&
                dom_engine_url_attribute_get(elem_item, &url_value, string_attr)) return url_value;
        StrView reflected = {};
        reflected.str = dom_element_attribute_value_ns(elem, "", string_attr, &reflected.length);
        return reflected.str ? dom_string_from_view(reflected) : js_name_item("");
    }

    // HTMLInputElement.defaultChecked — reflects `checked` content attribute
    if (prop_id == JS_DOM_PROP_DEFAULT_CHECKED && _is_tag(elem, "input")) {
        return (Item){.item = b2it(elem->has_attribute("checked"))};
    }
    // HTMLOptionElement.defaultSelected — reflects `selected` content attribute
    if (prop_id == JS_DOM_PROP_DEFAULT_SELECTED && _is_tag(elem, "option")) {
        return (Item){.item = b2it(elem->has_attribute("selected"))};
    }
    // HTMLOutputElement.defaultValue tracks text in default mode and the saved
    // reset value after a value setter switches the control to value mode.
    if (prop_id == JS_DOM_PROP_DEFAULT_VALUE && _is_tag(elem, "output")) {
        return dom_output_default_value(elem);
    }
    // HTMLOutputElement.value is always the current descendant text content.
    if (prop_id == JS_DOM_PROP_VALUE && _is_tag(elem, "output")) {
        return dom_text_content_item(elem);
    }
    // tabIndex — reflects `tabindex` as integer, otherwise returns the HTML
    // default for elements that are naturally focusable.
    if (prop_id == JS_DOM_PROP_TAB_INDEX) {
        long parsed = 0;
        if (dom_has_valid_int_attr(elem, "tabindex", &parsed))
            return (Item){.item = i2it(parsed)};
        return (Item){.item = i2it(dom_default_tab_index(elem))};
    }
    // Radiant_Design_Editable.md §13: inputMode/enterKeyHint
    // are enumerated reflected attributes. The IDL getter canonicalises the
    // value (lowercase, one of the listed keywords) and returns "" for
    // missing/unknown — matches HTML spec "reflect ... limited to known
    // values" semantics. These are hints to the IME / on-screen keyboard;
    // the focus-time forwarding stub in update_focus_state() reads them.
    if (prop_id == JS_DOM_PROP_INPUT_MODE) {
        const char* v = elem->get_attribute("inputmode");
        if (!v) return js_name_item("");
        // Canonicalise to lowercase and validate against the spec keyword set.
        char buf[16];
        size_t len = str_copy(buf, sizeof(buf), v, strlen(v));
        str_lower_inplace(buf, len);
        const char* keywords[] = {
            "none", "text", "decimal", "numeric",
            "tel", "search", "email", "url", nullptr
        };
        const char* out = "";
        for (int k = 0; keywords[k]; k++) {
            if (strcmp(buf, keywords[k]) == 0) { out = keywords[k]; break; }
        }
        return js_name_item(out);
    }
    if (prop_id == JS_DOM_PROP_ENTER_KEY_HINT) {
        const char* v = elem->get_attribute("enterkeyhint");
        if (!v) return js_name_item("");
        char buf[16];
        size_t len = str_copy(buf, sizeof(buf), v, strlen(v));
        str_lower_inplace(buf, len);
        const char* keywords[] = {
            "enter", "done", "go", "next", "previous", "search", "send", nullptr
        };
        const char* out = "";
        for (int k = 0; keywords[k]; k++) {
            if (strcmp(buf, keywords[k]) == 0) { out = keywords[k]; break; }
        }
        return js_name_item(out);
    }
    // Radiant_Design_Editable.md §13:
    // contentEditable returns "true"/"false"/"plaintext-only"/"inherit".
    // isContentEditable is the computed property — walks ancestors honouring
    // inheritance and ="false" islands.
    if (prop_id == JS_DOM_PROP_CONTENT_EDITABLE) {
        if (!elem->has_attribute("contenteditable")) {
            return js_name_item("inherit");
        }
        const char* out = dom_normalize_contenteditable(
            elem->get_attribute("contenteditable"));
        return js_name_item(out ? out : "inherit");
    }
    if (prop_id == JS_DOM_PROP_IS_CONTENT_EDITABLE) {
        // Walk ancestors. Editable iff the nearest ce-bearing ancestor has
        // value true|""|plaintext-only AND we are not inside a ce="false"
        // subtree below that host.
        bool saw_false = false;
        DomNode* p = (DomNode*)elem;
        while (p) {
            if (p->node_type == DOM_NODE_ELEMENT) {
                DomElement* e = (DomElement*)p;
                if (e->has_attribute("contenteditable")) {
                    const char* v = e->get_attribute("contenteditable");
                    if (!v || *v == '\0' || str_icmp_cstr(v, "true") == 0 ||
                        str_icmp_cstr(v, "plaintext-only") == 0) {
                        return (Item){.item = b2it(!saw_false)};
                    }
                    if (str_icmp_cstr(v, "false") == 0) {
                        saw_false = true;
                    }
                }
            }
            p = p->parent;
        }
        return (Item){.item = ITEM_FALSE};
    }
    if (prop_id == JS_DOM_PROP_AUTOCAPITALIZE) {
        return js_name_item(dom_get_autocapitalize(elem));
    }
    if (prop_id == JS_DOM_PROP_AUTOCORRECT) {
        return (Item){.item = b2it(dom_get_autocorrect(elem))};
    }
    if (prop_id == JS_DOM_PROP_SPELLCHECK) {
        return (Item){.item = b2it(dom_get_spellcheck(elem))};
    }
    if (prop_id == JS_DOM_PROP_WRITING_SUGGESTIONS) {
        return js_name_item(dom_get_writing_suggestions(elem));
    }
    if (prop_id == JS_DOM_PROP_DATASET) {
        return dom_dataset_property(elem_item);
    }
    // autofocus boolean reflection (HTML global attribute).
    if (prop_id == JS_DOM_PROP_AUTOFOCUS) {
        return (Item){.item = b2it(elem->has_attribute("autofocus"))};
    }

    // formAction / formMethod / formEnctype / formTarget / formNoValidate
    // (HTMLButtonElement and HTMLInputElement). Per spec, `formAction` getter
    // returns the document's URL when the attribute is missing or empty.
    if (_is_tag(elem, "input") || _is_tag(elem, "button")) {
        if (prop_id == JS_DOM_PROP_FORM_ACTION) {
            const char* v = elem->get_attribute("formaction");
            if (v && *v) return js_name_item(v);
            // fall back to document URL
            DomDocument* doc = elem->doc;
            const char* doc_url = "";
            if (doc && doc->url) {
                const char* href = url_get_href(doc->url);
                if (href) doc_url = href;
            }
            return js_name_item(doc_url);
        }
        if (prop_id == JS_DOM_PROP_FORM_METHOD) {
            const char* v = elem->get_attribute("formmethod");
            return js_name_item(_normalise_method(v));
        }
        if (prop_id == JS_DOM_PROP_FORM_ENCTYPE) {
            const char* v = elem->get_attribute("formenctype");
            return js_name_item(_normalise_enctype(v));
        }
        if (prop_id == JS_DOM_PROP_FORM_NO_VALIDATE) {
            return (Item){.item = b2it(elem->has_attribute("formnovalidate"))};
        }
    }

    // ------------------------------------------------------------------
    // F-4: Constraint Validation API property getters
    // ------------------------------------------------------------------
    // willValidate: true if element is a candidate for constraint validation
    if (prop_id == JS_DOM_PROP_WILL_VALIDATE) {
        bool is_form_ctrl = elem->tag_name() && (
            str_icmp_cstr(elem->tag_name(), "input") == 0 ||
            str_icmp_cstr(elem->tag_name(), "select") == 0 ||
            str_icmp_cstr(elem->tag_name(), "textarea") == 0 ||
            str_icmp_cstr(elem->tag_name(), "button") == 0);
        if (!is_form_ctrl) return (Item){.item = ITEM_FALSE};
        return (Item){.item = b2it(!_elem_is_barred(elem))};
    }
    // validity: returns a ValidityState object
    if (prop_id == JS_DOM_PROP_VALIDITY) {
        return _build_validity_state(elem);
    }
    // validationMessage: custom validity message or empty string
    if (prop_id == JS_DOM_PROP_VALIDATION_MESSAGE) {
        // Barred elements (disabled, readonly, etc.) always have empty validationMessage
        bool is_form_ctrl = elem->tag_name() && (
            str_icmp_cstr(elem->tag_name(), "input") == 0 ||
            str_icmp_cstr(elem->tag_name(), "select") == 0 ||
            str_icmp_cstr(elem->tag_name(), "textarea") == 0 ||
            str_icmp_cstr(elem->tag_name(), "button") == 0);
        if (!is_form_ctrl || _elem_is_barred(elem)) {
            return js_name_item("");
        }
        if (elem->form_storage() && elem->form_storage()->custom_validity_msg &&
            elem->form_storage()->custom_validity_msg[0] != '\0') {
            return js_name_item(elem->form_storage()->custom_validity_msg);
        }
        return js_name_item("");
    }

    // ------------------------------------------------------------------
    // F-1: HTMLFormElement named getter — `form["name"]` returns the
    // listed control whose name or id matches. If multiple controls match,
    // returns a live RadioNodeList. If none match,
    // falls through to expando / attribute lookup.
    // ------------------------------------------------------------------
    if (_is_tag(elem, "form") && prop && *prop) {
        // Skip standard IDL props (already handled above) and known DOM methods
        // to avoid shadowing them.
        if (!dom_form_named_getter_reserved_name(prop)) {
            RootFrame named_roots(2);
            Rooted<Item> named_key(named_roots, prop_name);
            Rooted<Item> controls(named_roots, dom_live_form_elements_bridge(elem));
            Item match = ItemNull;
            if (dom_child_collection_named_get(controls.get(), named_key.get(), &match))
                return match;
        }
    }

    // Dynamic event attributes compiled through setAttribute("onclick", ...)
    // live in the expando table. Prefer the compiled handler over the raw
    // attribute text so EventTarget dispatch can invoke it.
    char event_prop_name[64];
    if (dom_event_attr_name(prop, event_prop_name, sizeof(event_prop_name))) {
        Item exp_map = expando_get_map((DomNode*)elem);
        if (exp_map.item != ITEM_NULL) {
            Item val = dom_realm_get_name(exp_map, event_prop_name);
            if (val.item != ITEM_NULL && !is_js_undefined(val)) {
                return val;
            }
        }
    }

    // fall back to native element attribute access
    if (!elem->is_synthetic()) {
        const char* attr_val = elem->get_attribute(prop);
        if (attr_val) {
            return js_name_item(attr_val);
        }
    }

    // check expando properties (arbitrary JS values stored on this DOM node)
    {
        Item exp_map = expando_get_map((DomNode*)elem);
        if (exp_map.item != ITEM_NULL) {
            Item key = js_name_item(prop);
            if (expando_map_has_key(exp_map, key)) {
                return dom_realm_get(exp_map, key);
            }
        }
    }

    // The prototype chain is realm shape, not DOM mechanism (ES33/D9.5.4). With
    // no realm bound there is nothing to walk, and reaching for one anyway
    // faulted: the lookup builds an intrinsic constructor, which allocates from
    // the JS realm's pool, so a Lambda-only script died on a null pool -- e.g.
    // `dom.node_value(element)`, whose property has no element case and fell
    // through to here (ESO81).
    if (dom_realm_active()) {
        if (prop_id == JS_DOM_PROP___PROTO__) return dom_realm_prototype_of(elem_item);
        bool proto_found = false;
        Item proto_value = dom_realm_prototype_lookup(elem_item, prop_name, &proto_found);
        if (proto_found) return proto_value;
    }

    log_debug("dom_get_property: unknown property '%s' on <%s>",
              prop, elem->tag_name() ? elem->tag_name() : "?");
    return make_js_undefined();
}

// ============================================================================
// Element Property Set
// ============================================================================

// Helper: convert camelCase JS property name to CSS hyphenated form
// e.g., "fontFamily" → "font-family", "borderWidth" → "border-width"
// "cssFloat" → "float", "display" → "display"
extern "C" bool dom_style_camel_to_css_prop(const char* js_prop, char* css_buf, size_t buf_size) {
    if (!css_buf || !buf_size) return false;
    css_buf[0] = '\0';
    if (!js_prop) return false;
    bool literal = (js_prop[0] == '-' && js_prop[1] == '-') || strcmp(js_prop, "cssText") == 0;
    if (strcmp(js_prop, "cssFloat") == 0) js_prop = "float";
    size_t out = 0;
    for (size_t i = 0; js_prop[i]; i++) {
        char c = js_prop[i];
        bool upper = !literal && c >= 'A' && c <= 'Z';
        // An overflowing name is absent, never a different truncated CSS property.
        if (buf_size - out <= (upper ? 2u : 1u)) { css_buf[0] = '\0'; return false; }
        if (upper) css_buf[out++] = '-';
        css_buf[out++] = upper ? (char)(c + 32) : c;
    }
    css_buf[out] = '\0';
    return true;
}


extern "C" Item dom_set_property_impl(Item elem_item, Item prop_name, Item value) {
    DomNode* node = (DomNode*)dom_unwrap_element(elem_item);
    if (!node) {
        log_debug("dom_set_property: not a DOM node");
        return ItemNull;
    }

    const char* prop = fn_to_cstr(prop_name);
    JsDomPropId prop_id = dom_prop_id(prop);
    if (!prop) return ItemNull;

    if (node->node_type == DOM_NODE_DOCTYPE &&
            (prop_id == JS_DOM_PROP_NODE_VALUE || prop_id == JS_DOM_PROP_TEXT_CONTENT)) return value;

    if (DomAttr* attribute = node->as_attribute()) {
        if (prop_id == JS_DOM_PROP_VALUE || prop_id == JS_DOM_PROP_NODE_VALUE ||
            prop_id == JS_DOM_PROP_TEXT_CONTENT) {
            RootFrame roots(3);
            Rooted<Item> value_root(roots, js_to_string(
                prop_id != JS_DOM_PROP_VALUE && value.item == ITEM_NULL ? js_name_item("") : value));
            JS_RETURN_IF_ERROR(value_root.get());
            Rooted<Item> name_root(roots, js_name_item(attribute->qualified_name));
            Rooted<Item> namespace_root(roots, js_name_item(attribute->namespace_uri));
            if (attribute->owner_element) {
                // Attr.value targets its expanded name even when a different attribute has the same QName.
                return dom_core_set_attribute_ns(dom_wrap_element(attribute->owner_element),
                    namespace_root.get(), name_root.get(), value_root.get());
            }
            return dom_attribute_node_set_value(attribute, dom_item_text_view(value_root.get()))
                ? value_root.get() : ItemError;
        }
        expando_set_property(node, prop_name, value);
        return value;
    }

    // text node CharacterData aliases
    if (node->is_text() &&
        (prop_id == JS_DOM_PROP_DATA ||
         prop_id == JS_DOM_PROP_NODE_VALUE ||
         prop_id == JS_DOM_PROP_TEXT_CONTENT)) {
        DomText* text_node = node->as_text();
        // CharacterData setters accept DOMString, so numeric/boolean values
        // must be converted instead of being mistaken for an absent string.
        Item new_text = prop_id != JS_DOM_PROP_DATA && value.item == ITEM_NULL
            ? ItemNull : js_to_string(value);
        JS_RETURN_IF_ERROR(dom_replace_text_data(text_node, 0, dom_text_utf16_length(text_node), new_text));
        return value;
    }

    if (node->is_comment() &&
            (prop_id == JS_DOM_PROP_DATA || prop_id == JS_DOM_PROP_NODE_VALUE ||
             prop_id == JS_DOM_PROP_TEXT_CONTENT)) {
        RootFrame roots(1);
        Rooted<Item> converted(roots, prop_id != JS_DOM_PROP_DATA && value.item == ITEM_NULL
            ? js_name_item("") : js_to_string(value));
        JS_RETURN_IF_ERROR(converted.get());
        DomComment* comment = node->as_comment();
        StrView old = {comment->content, comment->length};
        if (dom_comment_set_content(comment, dom_item_text_view(converted.get()), dom_node_ancestor_document(node))) {
            dom_record_mutation_detail(DOM_JS_MUTATION_TEXT, node, node->parent, 0);
            dom_notify_mutation_detail_n(DOM_JS_MUTATION_TEXT, node, node->parent, nullptr, old.str, old.length);
        }
        return value;
    }

    // CharacterData wrappers are ordinary JS objects too. Cleanup code in
    // DOM libraries stores bookkeeping on Text/Comment nodes before removal.
    if (!node->is_element()) {
        expando_set_property(node, prop_name, value);
        return value;
    }
    DomElement* elem = node->as_element();

    // container nodeValue and Document/DocumentType textContent setters are inert.
    if (prop_id == JS_DOM_PROP_NODE_VALUE ||
            (prop_id == JS_DOM_PROP_TEXT_CONTENT &&
             elem->tag_name() && strcmp(elem->tag_name(), "#document") == 0)) return value;

    // Document writes (title, location, designMode, ...) land on the Document,
    // and the document node is the Document (ESO101). Without this the node
    // would read as a Document but not accept one's writes.
    if (elem->tag_name() && strcmp(elem->tag_name(), "#document") == 0) {
        return dom_document_proxy_set_property(prop_name, value);
    }
    if (DomGaugeField gauge_field = dom_gauge_field(elem, prop)) {
        bool positive = elem->tag() == MARKUP_NAME_PROGRESS && gauge_field == &HtmlGaugeValues::maximum;
        return dom_set_gauge_field(elem_item, prop_name, value, positive);
    }
    if (elem->tag_id == MARKUP_NAME_DIALOG && strcmp(prop, "returnValue") == 0) {
        RootFrame roots(3);
        Rooted<Item> target(roots, elem_item);
        Rooted<Item> original(roots, value);
        Rooted<Item> converted(roots, js_to_string(original.get()));
        if (item_is_error(converted.get())) return converted.get();
        Item stored = dom_dialog_store_return_value(elem, converted.get());
        return item_is_error(stored) ? stored : original.get();
    }
    if (prop_id == JS_DOM_PROP_OPEN && dom_element_is_html_tag(elem, MARKUP_NAME_DIALOG)) {
        return dom_core_toggle_attribute(elem_item, prop_name, Item{.item = b2it(js_is_truthy(value))});
    }

    if (const DomElementRef* aria_ref = dom_aria_ref_for_property(prop)) {
        return dom_element_ref_set(elem, aria_ref, value);
    }

    if (_is_tag(elem, "table") && prop_id == JS_DOM_PROP_T_HEAD) {
        // Insertion can collect wrappers still needed to replace the old section.
        RootFrame roots(3);
        Rooted<Item> replacement_arg(roots, value);
        Rooted<Item> previous(roots, dom_table_first_section(elem, "thead"));
        if (get_type_id(value) == LMD_TYPE_NULL) {
            if (get_type_id(previous.get()) != LMD_TYPE_NULL) {
                JS_ASSIGN_OR_RETURN(removed,
                    dom_remove_child_bridge(elem, previous.get()));
            }
            return value;
        }
        DomNode* replacement = (DomNode*)dom_unwrap_element(replacement_arg.get());
        if (!replacement || !replacement->is_element() ||
                !_is_tag(replacement->as_element(), "thead")) {
            return dom_raise_type_error("tHead must be a thead element or null");
        }
        if (replacement_arg.get().item == previous.get().item) return value;
        DomNode* first = dom_first_script_visible_child(elem);
        Rooted<Item> reference(roots,
            first ? dom_wrap_element(first) : ItemNull);
        JS_ASSIGN_OR_RETURN(inserted,
            dom_insert_before_bridge(elem, replacement_arg.get(), reference.get()));
        if (get_type_id(previous.get()) != LMD_TYPE_NULL) {
            JS_ASSIGN_OR_RETURN(removed,
                dom_remove_child_bridge(elem, previous.get()));
        }
        return value;
    }

    if (prop_id == JS_DOM_PROP_DISABLED &&
        _is_tag(elem, "style")) {
        // HTMLStyleElement.disabled toggles its associated sheet, not an attribute.
        Item sheet = dom_cssom_get_element_sheet(elem_item);
        dom_cssom_stylesheet_set_disabled(sheet, js_is_truthy(value));
        return value;
    }

    if (prop_id == JS_DOM_PROP_STYLE) {
        const char* style_text = dom_to_attr_cstr(value);
        const char* old_value = elem->get_attribute("style");
        if (elem->set_attribute("style", style_text)) {
            // assigning style forwards the same authored-attribute notifications as CSSOM.
            elem->set_styles_resolved(false);
            dom_notify_inline_style_mutation(elem, CSS_PROPERTY_UNKNOWN, old_value);
        }
        log_debug("dom_set_property: set style='%.50s' on <%s>",
                  style_text, elem->tag_name() ? elem->tag_name() : "?");
        return value;
    }

    auto item_to_scroll_value = [](Item scroll_value) -> float {
        TypeId value_type = get_type_id(scroll_value);
        if (value_type == LMD_TYPE_INT) return (float)it2i(scroll_value);
        if (value_type == LMD_TYPE_INT64) {
            // CSSOM scroll setters must preserve signed wide integers, used by
            // JS unary-minus numeric lowering for vertical-rl scrollLeft.
            return (float)it2l(scroll_value);
        }
        if (value_type == LMD_TYPE_FLOAT) return (float)it2d(scroll_value);
        if (value_type == LMD_TYPE_BOOL) return it2b(scroll_value) ? 1.0f : 0.0f;
        if (value_type == LMD_TYPE_STRING) {
            const char* text = dom_to_attr_cstr(scroll_value);
            {
                char* end = nullptr;
                double parsed = strtod(text, &end);
                if (end != text) return (float)parsed;
            }
        }
        return 0.0f;
    };

    if (prop_id == JS_DOM_PROP_SCROLL_TOP || prop_id == JS_DOM_PROP_SCROLL_LEFT) {
        float scroll_value = item_to_scroll_value(value);

        bool is_vertical = prop_id == JS_DOM_PROP_SCROLL_TOP;
        bool is_root_scroll_target = dom_is_root_scroll_target(elem);
        float old_scroll_x = 0.0f;
        float old_scroll_y = 0.0f;
        dom_scroll_observed_position(elem, &old_scroll_x, &old_scroll_y);

        if (is_root_scroll_target && elem->doc) {
            // Before first layout there is no viewport range; afterwards the
            // CSSOM getter must expose the clamped position immediately.
            if (scroll_value < 0.0f) scroll_value = 0.0f;
            float next_x = is_vertical ? old_scroll_x : scroll_value;
            float next_y = is_vertical ? scroll_value : old_scroll_y;
            if (dom_scroll_operation_override.active) {
                next_x = dom_scroll_operation_override.x;
                next_y = dom_scroll_operation_override.y;
            }
            // The atomic two-axis API path must retain the root setter's
            // nonnegative viewport range on both coordinates.
            if (next_x < 0.0f) next_x = 0.0f;
            if (next_y < 0.0f) next_y = 0.0f;
            DocState* state = elem->doc->state;
            if (state && dom_has_committed_geometry_snapshot(elem->doc) &&
                elem->scroller && dom_engine_scroll_property(elem)->pane) {
                ScrollPane* pane = dom_engine_scroll_property(elem)->pane;
                // A committed CSSOM scroll write must use the same snap positions
                // as wheel scrolling before its value becomes observable.
                scroll_snap_adjust_position(lam::view_as_block(static_cast<View*>(elem)),
                    &next_x, &next_y);
                bool smooth = dom_scroll_should_animate(elem) &&
                    dom_engine_scroll_begin_smooth(state, static_cast<View*>(elem),
                        pane, next_x, next_y);
                if (!smooth) {
                    dom_engine_scroll_cancel_smooth(state, static_cast<View*>(elem));
                    scroll_state_set_position_for_view(state, static_cast<View*>(elem),
                        pane, next_x, next_y, true);
                }
                scroll_state_get_position_for_view(state, static_cast<View*>(elem),
                    pane, &next_x, &next_y, nullptr, nullptr);
            } else if (_js_current_ui_context &&
                       dom_has_committed_geometry_snapshot(elem->doc)) {
                // Some headless documents have no native root pane. Their
                // committed content and viewport still define the same range.
                float max_x = dom_scrollable_extent(elem, true) -
                    _js_current_ui_context->viewport_width;
                float max_y = dom_scrollable_extent(elem, false) -
                    _js_current_ui_context->viewport_height;
                if (max_x < 0.0f) max_x = 0.0f;
                if (max_y < 0.0f) max_y = 0.0f;
                if (next_x > max_x) next_x = max_x;
                if (next_y > max_y) next_y = max_y;
            }
            elem->doc->pending_viewport_scroll_x = next_x;
            elem->doc->pending_viewport_scroll_y = next_y;
            log_debug("dom_set_property: pending viewport %s=%.1f on <%s>",
                      prop, is_vertical ? next_y : next_x, elem->tag_name());
            dom_queue_scroll_event(elem, old_scroll_x, old_scroll_y);
            return value;
        }

        // loading lifecycle bookkeeping can outlive a published geometry read;
        // only a missing snapshot/state makes this pane provisional.
        bool layout_pending = elem->doc && (!elem->doc->state ||
            !dom_has_committed_geometry_snapshot(elem->doc));
        bool vertical_rl_signed_scroll = !is_vertical && scroll_value < 0.0f &&
            dom_engine_element_has_vertical_rl_flow(elem);
        // An absent embed property has no flex state in the native default.
        const FlexProp* flex = elem->embed ? dom_engine_embed_property(elem)->flex : nullptr;
        CssEnum flex_direction = flex
            ? (CssEnum)flex->direction
            : dom_engine_element_specified_keyword(elem, CSS_PROPERTY_FLEX_DIRECTION, CSS_VALUE_ROW);
        bool column_reverse_signed_scroll = is_vertical && scroll_value < 0.0f &&
            flex_direction == CSS_VALUE_COLUMN_REVERSE;
        bool signed_scroll = vertical_rl_signed_scroll || column_reverse_signed_scroll;
        bool signed_range_unresolved = signed_scroll && elem->scroller &&
            dom_engine_scroll_property(elem)->pane &&
            (is_vertical ? dom_engine_scroll_property(elem)->pane->v_min_scroll >= 0.0f
                         : dom_engine_scroll_property(elem)->pane->h_min_scroll >= 0.0f);
        // CSS Overflow permits negative offsets for vertical-rl and column-reverse
        // flex flows; preserve them while the pane still has its [0, 0]
        // provisional range so final layout can clamp against real overflow.
        if ((!elem->scroller || !dom_engine_scroll_property(elem)->pane) && scroll_value < 0.0f &&
            !signed_scroll) {
            // Without a committed pane there is no writing-mode-specific
            // signed range to validate against, so pending element scroll
            // state must retain the ordinary non-negative origin.
            scroll_value = 0.0f;
        }
        if (elem->scroller && dom_engine_scroll_property(elem)->pane && !layout_pending &&
            !signed_range_unresolved) {
            float current_x = 0.0f;
            float current_y = 0.0f;
            DocState* state = elem->doc ? elem->doc->state : nullptr;
            scroll_state_get_position_for_view(state, static_cast<View*>(elem),
                dom_engine_scroll_property(elem)->pane, &current_x, &current_y, NULL, NULL);
            float next_x = is_vertical ? current_x : scroll_value;
            float next_y = is_vertical ? scroll_value : current_y;
            if (dom_scroll_operation_override.active) {
                next_x = dom_scroll_operation_override.x;
                next_y = dom_scroll_operation_override.y;
            }
            scroll_snap_adjust_position(lam::view_as_block(static_cast<View*>(elem)),
                &next_x, &next_y);
            bool smooth = dom_scroll_should_animate(elem) &&
                dom_engine_scroll_begin_smooth(state, static_cast<View*>(elem),
                    dom_engine_scroll_property(elem)->pane, next_x, next_y);
            if (!smooth) {
                dom_engine_scroll_cancel_smooth(state, static_cast<View*>(elem));
                scroll_state_set_position_for_view(state, static_cast<View*>(elem),
                    dom_engine_scroll_property(elem)->pane, next_x, next_y, false);
            }
            if (is_vertical) elem->set_has_pending_element_scroll_y(false);
            else elem->set_has_pending_element_scroll_x(false);
            log_debug("dom_set_property: set %s=%.1f on <%s>",
                      prop, scroll_value, elem->tag_name() ? elem->tag_name() : "?");
            dom_queue_scroll_event(elem, old_scroll_x, old_scroll_y);
            return value;
        }

        // initial script execution can see a pane before flex sizing computes its max;
        // defer the requested scroll so finalization clamps it against the real overflow.
        if (dom_scroll_operation_override.active) {
            float pending_x = dom_scroll_operation_override.x;
            float pending_y = dom_scroll_operation_override.y;
            if (!elem->scroller || !dom_engine_scroll_property(elem)->pane) {
                // A combined call bypasses the scalar setter's provisional
                // range check; apply it to both axes before retaining them.
                if (pending_x < 0.0f &&
                    !dom_engine_element_has_vertical_rl_flow(elem)) {
                    pending_x = 0.0f;
                }
                if (pending_y < 0.0f && flex_direction != CSS_VALUE_COLUMN_REVERSE) {
                    pending_y = 0.0f;
                }
            }
            elem->set_pending_scroll_x(pending_x);
            elem->set_pending_scroll_y(pending_y);
            elem->set_has_pending_element_scroll_x(true);
            elem->set_has_pending_element_scroll_y(true);
            dom_queue_scroll_event(elem, old_scroll_x, old_scroll_y);
            return value;
        }
        if (is_vertical) {
            elem->set_pending_scroll_y(scroll_value);
            elem->set_has_pending_element_scroll_y(true);
        } else {
            elem->set_pending_scroll_x(scroll_value);
            elem->set_has_pending_element_scroll_x(true);
        }
        log_debug("dom_set_property: pending element %s=%.1f on <%s>",
                  prop, scroll_value, elem->tag_name() ? elem->tag_name() : "?");
        dom_queue_scroll_event(elem, old_scroll_x, old_scroll_y);
        return value;
    }

    if (prop_id == JS_DOM_PROP_SRCDOC && _is_tag(elem, "iframe")) {
        elem->set_attribute("srcdoc", dom_to_attr_cstr(value));
        // srcdoc can be assigned after the browsing context was lazily cached;
        // rehydrate that existing blank document before dispatching its load.
        dom_after_srcdoc_set((void*)elem);
        dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent,
                            "srcdoc");
        return value;
    }

    // classList's PutForwards=value setter updates the class attribute without replacing its wrapper.
    if (prop_id == JS_DOM_PROP_CLASS_NAME || prop_id == JS_DOM_PROP_CLASS_LIST) {
        JS_RETURN_IF_ERROR(dom_core_set_attribute(elem_item, js_name_item("class"), value));
        return value;
    }
    if (prop_id == JS_DOM_PROP_PART) {
        // PutForwards=value reflects the content attribute while retaining list identity.
        JS_RETURN_IF_ERROR(dom_core_set_attribute_ns(elem_item, ItemNull, js_name_item("part"), value));
        return value;
    }

    // Radiant_Design_Editable.md §13:
    // contentEditable setter validates per HTML spec. Empty string maps to
    // "inherit" (attribute removed). Invalid values are a SyntaxError — we
    // log and ignore; the proper raise will be wired through the JS
    // DOMException machinery in a follow-up.
    if (prop_id == JS_DOM_PROP_CONTENT_EDITABLE) {
        const char* s = nullptr;
        if (get_type_id(value) == LMD_TYPE_BOOL) {
            s = it2b(value) ? "true" : "false";
        } else {
            s = dom_to_attr_cstr(value);
        }
        if (*s == '\0') {
            elem->remove_attribute("contenteditable");
            dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent);
            return value;
        }
        const char* normalized = dom_normalize_contenteditable(s);
        if (!normalized) {
            log_debug("dom_contentEditable_setter_syntax_error: invalid value '%s'", s);
            return dom_throw_syntax_error("Invalid contentEditable value");
        }
        if (strcmp(normalized, "inherit") == 0) {
            elem->remove_attribute("contenteditable");
            dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent);
            return value;
        }
        elem->set_attribute("contenteditable", normalized);
        dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent,
                            "contenteditable");
        return value;
    }

    if (prop_id == JS_DOM_PROP_AUTOCAPITALIZE) {
        const char* s = dom_to_attr_cstr(value);
        elem->set_attribute("autocapitalize", s);
        dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent,
                            "autocapitalize");
        return value;
    }

    if (prop_id == JS_DOM_PROP_AUTOCORRECT) {
        elem->set_attribute("autocorrect", js_is_truthy(value) ? "on" : "off");
        dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent);
        return value;
    }

    if (prop_id == JS_DOM_PROP_SPELLCHECK) {
        const char* s = js_is_truthy(value) ? "true" : "false";
        TypeId vt = get_type_id(value);
        if (vt == LMD_TYPE_STRING || vt == LMD_TYPE_SYMBOL) {
            s = dom_to_attr_cstr(value);
        }
        elem->set_attribute("spellcheck", s);
        dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent);
        return value;
    }

    if (prop_id == JS_DOM_PROP_WRITING_SUGGESTIONS) {
        const char* s = js_is_truthy(value) ? "true" : "false";
        TypeId vt = get_type_id(value);
        if (vt == LMD_TYPE_STRING || vt == LMD_TYPE_SYMBOL) {
            s = dom_to_attr_cstr(value);
        }
        elem->set_attribute("writingsuggestions", s);
        dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent);
        return value;
    }

    // id
    if (prop_id == JS_DOM_PROP_ID) {
        if (elem->doc && elem->doc->document_pool)
            JS_RETURN_IF_ERROR(dom_core_set_attribute(elem_item, js_name_item("id"), value));
        return value;
    }

    if (prop_id == JS_DOM_PROP_SLOT) {
        const char* slot_name = dom_to_attr_cstr(value);
        const char* old_value = elem->get_attribute("slot");
        elem->set_attribute("slot", slot_name ? slot_name : "");
        dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem,
                               elem->parent, "slot", old_value);
        return value;
    }

    // innerText: replace children while preserving line breaks as <br> nodes.
    if (prop_id == JS_DOM_PROP_INNER_TEXT) {
        // HTMLElement.innerText is a DOMString setter, so convert primitive values too.
        const char* text_str = dom_to_dom_string_cstr(value);
        if (text_str) {
            dom_detach_all_children(elem);

            const char* segment = text_str;
            const char* p = text_str;
            while (true) {
                if (*p == '\n' || *p == '\r' || *p == '\0') {
                    size_t segment_len = (size_t)(p - segment);
                    if (segment_len > 0) {
                        DomText* text_node = DomText::create_copy(
                            segment, segment_len, elem);
                        if (text_node) {
                            ((DomNode*)elem)->append_child((DomNode*)text_node);
                            dom_post_insert((DomNode*)elem, (DomNode*)text_node);
                        }
                    }
                    if (*p == '\0') break;
                    MarkBuilder builder(elem->doc->input);
                    Item br_item = builder.element("br").final();
                    if (get_type_id(br_item) == LMD_TYPE_ELEMENT &&
                        br_item.element) {
                        DomElement* br_elem = dom_element_create(
                            elem->doc, "br", br_item.element);
                        if (br_elem) {
                            ((DomNode*)elem)->append_child((DomNode*)br_elem);
                            dom_post_insert((DomNode*)elem, (DomNode*)br_elem);
                        }
                    }
                    if (*p == '\r' && p[1] == '\n') p++;
                    p++;
                    segment = p;
                    continue;
                }
                p++;
            }
            log_debug("dom_set_property: set innerText on <%s>",
                      elem->tag_name() ? elem->tag_name() : "?");
            // innerText is parent-local child replacement, so keep the detailed
            // remove/insert records for incremental reconcile.
            dom_mutation_notify();
        }
        return value;
    }

    // HTMLScriptElement.text shares textContent's child replacement semantics.
    if (prop_id == JS_DOM_PROP_TEXT_CONTENT ||
            (prop_id == JS_DOM_PROP_TEXT && _is_tag(elem, "script"))) {
        // Node.textContent performs DOMString conversion; reactive libraries
        // routinely assign numbers directly from their data model.
        Item text = value.item == ITEM_NULL ? js_name_item("") : js_to_string(value);
        JS_RETURN_IF_ERROR(text);
        if (!dom_replace_text_content(elem, text)) return ItemNull;
        return value;
    }

    if (prop_id == JS_DOM_PROP_INNER_HTML) {
        RootFrame roots(1);
        Rooted<Item> markup(roots, dom_markup_for_assignment(value));
        JS_RETURN_IF_ERROR(markup.get());
        dom_replace_inner_html(elem, strview_init(markup.get().get_chars(), markup.get().get_len()), true);
        return value;
    }
    if (prop_id == JS_DOM_PROP_OUTER_HTML && dom_is_element(elem_item))
        return dom_set_outer_html(elem_item, value);

    // ------------------------------------------------------------------
    // Boolean IDL setters that must update internal state, not just the
    // content attribute. `checked` writes the live "checkedness" flag
    // (HTML §4.10.5.3.21).
    // ------------------------------------------------------------------
    if (prop_id == JS_DOM_PROP_CHECKED && _is_tag(elem, "input")) {
        _set_checkedness(elem, js_is_truthy(value));
        // Mark the dirty checkedness flag so subsequent `checked` content
        // attribute changes do not override the value.
        dom_expando_flag_set(elem, "__chkDirty", (Item){.item = b2it(true)});
        return value;
    }
    if (prop_id == JS_DOM_PROP_INDETERMINATE &&
        _is_tag(elem, "input") && strcmp(radiant_form_control_type(elem), "checkbox") == 0) {
        dom_set_indeterminate(elem, js_is_truthy(value));
        return value;
    }

    // input.defaultChecked setter — reflects `checked` attribute. Per spec,
    // when the dirty checkedness flag is false, current checkedness also
    // updates to match the new default.
    if (prop_id == JS_DOM_PROP_DEFAULT_CHECKED && _is_tag(elem, "input")) {
        bool t = js_is_truthy(value);
        if (t) elem->set_attribute("checked", "");
        else   elem->remove_attribute("checked");
        bool dirty = dom_expando_flag_is(elem, "__chkDirty");
        if (!dirty) _set_checkedness(elem, t);
        return value;
    }

    if (_is_tag(elem, "output")) {
        if (prop_id == JS_DOM_PROP_DEFAULT_VALUE) {
            if (!dom_output_is_value_mode(elem)) {
                return dom_output_set_text(elem, value) ? value : ItemNull;
            }
            RootFrame roots(2);
            Rooted<Item> value_root(roots, js_to_string(value));
            JS_RETURN_IF_ERROR(value_root.get());
            Rooted<Item> exp_root(roots, expando_get_or_create_map((DomNode*)elem));
            if (exp_root.get().item == ITEM_NULL) return ItemNull;
            dom_realm_set_cstr(exp_root.get(), "__outputDefaultValue", value_root.get());
            return value;
        }
        if (prop_id == JS_DOM_PROP_VALUE) {
            if (!dom_output_is_value_mode(elem)) {
                RootFrame roots(2);
                Rooted<Item> exp_root(roots, expando_get_or_create_map((DomNode*)elem));
                Rooted<Item> default_root(roots, dom_text_content_item(elem));
                if (exp_root.get().item == ITEM_NULL) return ItemNull;
                dom_realm_set_cstr(exp_root.get(), "__outputDefaultValue", default_root.get());
                dom_realm_set_cstr(exp_root.get(), "__outputValueMode",
                    (Item){.item = b2it(true)});
            }
            return dom_output_set_text(elem, value) ? value : ItemNull;
        }
    }

    // ------------------------------------------------------------------
    // F-5: HTMLSelectElement / HTMLOptionElement IDL setters
    // ------------------------------------------------------------------
    if (_is_tag(elem, "select")) {
        if (prop_id == JS_DOM_PROP_VALUE) {
            RootFrame roots(1);
            Rooted<Item> converted(roots, js_to_string(value));
            JS_RETURN_IF_ERROR(converted.get());
            dom_select_apply_value(elem, dom_item_text_view(converted.get()));
            dom_expando_flag_set(elem, "__selDirty", (Item){.item = b2it(true)});
            return value;
        }
        if (prop_id == JS_DOM_PROP_SELECTED_INDEX) {
            _select_set_selected_index(elem, _select_index_from_item(value));
            return value;
        }
        if (prop_id == JS_DOM_PROP_LENGTH) {
            dom_select_set_length_bridge((void*)elem, value);
            return value;
        }
    }
    if (_is_tag(elem, "option")) {
        if (prop_id == JS_DOM_PROP_SELECTED) {
            bool selected = js_is_truthy(value);
            dom_apply_option_selected(elem, selected);
            return value;
        }
        // option.defaultSelected setter — reflects `selected` attribute.
        // When the dirty selectedness flag is false, current selectedness
        // updates to match the new default.
        if (prop_id == JS_DOM_PROP_DEFAULT_SELECTED) {
            bool t = js_is_truthy(value);
            if (t) elem->set_attribute("selected", "");
            else   elem->remove_attribute("selected");
            bool dirty = dom_expando_flag_is(elem, "__optDirty");
            if (!dirty) {
                _set_selectedness(elem, t);
                DomElement* sel = dom_select_option_owner(elem);
                if (sel) _select_ask_for_reset(sel);
            }
            return value;
        }
        if (prop_id == JS_DOM_PROP_VALUE) {
            RootFrame roots(1);
            Rooted<Item> converted(roots, js_to_string(value));
            JS_RETURN_IF_ERROR(converted.get());
            elem->set_attribute("value", dom_item_text_view(converted.get()));
            return value;
        }
        if (prop_id == JS_DOM_PROP_TEXT) {
            Item converted = js_to_string(value);
            JS_RETURN_IF_ERROR(converted);
            dom_replace_text_content(elem, converted);
            return value;
        }
        if (prop_id == JS_DOM_PROP_DEFAULT_SELECTED) {
            if (js_is_truthy(value)) elem->set_attribute("selected", "");
            else elem->remove_attribute("selected");
            return value;
        }
    }
    if (prop_id == JS_DOM_PROP_VALUE && _is_tag(elem, "input") && !tc_is_text_control_elem(elem)) {
        const char* s = dom_to_attr_cstr(value);
        RadiantInputValueKind kind = (RadiantInputValueKind)
            dom_engine_input_value_kind(radiant_form_control_type(elem));
        if (dom_input_kind_has_range(kind)) {
            // Numeric/date IDL values are live state; the content attribute is
            // only the default and must not replace it on each assignment.
            dom_engine_input_set_live_value(elem, s);
            dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent,
                "value");
            return value;
        }
        elem->set_attribute("value", s);
        if (elem->form_storage()) {
            elem->form_storage()->value = elem->get_attribute("value");
        }
        dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent);
        return value;
    }

    // ------------------------------------------------------------------
    // Text-control IDL setters — must intercept before the generic
    // expando/attribute fallback. Per HTML §4.10.6.
    // ------------------------------------------------------------------
    if (tc_is_text_control_elem(elem)) {
        if (prop_id == JS_DOM_PROP_VALUE) {
            return dom_text_control_set_value_bridge((void*)elem, value);
        }
        if (prop_id == JS_DOM_PROP_SELECTION_START) {
            return dom_text_control_set_selection_start_bridge((void*)elem, value);
        }
        if (prop_id == JS_DOM_PROP_SELECTION_END) {
            return dom_text_control_set_selection_end_bridge((void*)elem, value);
        }
        if (prop_id == JS_DOM_PROP_SELECTION_DIRECTION) {
            return dom_text_control_set_selection_direction_bridge((void*)elem, value);
        }
        if (prop_id == JS_DOM_PROP_DEFAULT_VALUE) {
            return dom_text_control_set_default_value_bridge((void*)elem, value);
        }
    }

    // ------------------------------------------------------------------
    // F-0: Reflected attribute setters
    //   - boolean: ToBoolean(value); truthy → set (empty), falsy → remove
    //   - integer: ToInt32(value); write decimal string to attribute
    //   - string : write attribute under spec attribute name (handles
    //              IDL→HTML name mapping like readOnly→readonly)
    // ------------------------------------------------------------------
    {
        if (prop_id == JS_DOM_PROP_TAB_INDEX) {
            long tab_index = 0;
            TypeId value_type = get_type_id(value);
            if (value_type == LMD_TYPE_INT) {
                tab_index = (long)it2i(value);
            } else if (value_type == LMD_TYPE_FLOAT) {
                tab_index = (long)it2d(value);
            } else {
                const char* text = dom_to_attr_cstr(value);
                char* end = nullptr;
                if (*text) {
                    long parsed = strtol(text, &end, 10);
                    if (end != text) tab_index = parsed;
                }
            }
            // Widgets assign tabIndex=-1 before calling focus(); storing it as
            // an expando drops the programmatic-focus eligibility and leaves
            // keyboard events on the previous control.
            char text[32];
            snprintf(text, sizeof(text), "%ld", tab_index);
            elem->set_attribute("tabindex", text);
            dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent);
            return value;
        }

        // Boolean reflection — handle BEFORE int/string so e.g. `disabled`
        // assignment of a non-bool truthy value writes empty string, not the
        // raw value.
        if (_is_bool_reflected(elem, prop)) {
            if (!strcmp(prop, "async") && dom_element_is_html_tag(elem, MARKUP_NAME_SCRIPT)) {
                // the IDL setter clears force-async even when no attribute needs removing.
                if (DomStyleRareExt* state = elem->ensure_rare_ext()) state->script_force_async_cleared = true;
            }
            const char* attr = _idl_to_attr_name(prop);
            if (!attr) attr = prop;
            // lowercase the attr name in case caller passed the camelCase form
            // verbatim (e.g. `readonly` already matches; `disabled` already
            // lowercase). Boolean reflected attrs we list above are already
            // in lowercase form via the mapping table.
            bool truthy = js_is_truthy(value);
            if (truthy) {
                elem->set_attribute(attr, "");
                if (strcmp(attr, "disabled") == 0) {
                    dom_recheck_focus_in(elem);
                }
            } else {
                elem->remove_attribute(attr);
                if (_is_tag(elem, "select") && strcmp(attr, "multiple") == 0) {
                    _select_ask_for_reset(elem);
                }
            }
            // IDL writes are attribute writes too: refresh the engine's constraint mirrors
            dom_reinit_behavior_if_constraint_attr(elem, attr);
            dom_cssom_owner_attribute_changed(elem, attr);
            dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent, attr);
            return value;
        }

        // Integer reflection — coerce to long, write canonical decimal.
        const char* int_attr = nullptr; int int_default = 0;
        if (_is_int_reflected(elem, prop, &int_attr, &int_default)) {
            long n = int_default;
            TypeId vt = get_type_id(value);
            if (vt == LMD_TYPE_INT) {
                n = (long)it2i(value);
            } else if (vt == LMD_TYPE_FLOAT) {
                double d = it2d(value);
                n = (long)d;
            } else {
                const char* s = dom_to_attr_cstr(value);
                if (*s) {
                    char* end = nullptr;
                    long parsed = strtol(s, &end, 10);
                    n = (end != s) ? parsed : 0;  // non-numeric → 0
                } else {
                    n = 0;
                }
            }
            if (n < 0) n = int_default;  // negative → reset to default
            bool canvas_dimension = elem->tag() == MARKUP_NAME_CANVAS &&
                (strcmp(int_attr, "width") == 0 || strcmp(int_attr, "height") == 0);
            if (canvas_dimension) {
                if ((unsigned long)n > UINT32_MAX ||
                    !dom_provider_call(dom_canvas_engine_ops(), &DomCanvasEngineOps::set_dimension, elem, strcmp(int_attr, "width") == 0,
                                                  (uint32_t)n)) {
                    return js_throw_range_error("Canvas dimensions exceed Radiant limits");
                }
            }
            char buf[32];
            snprintf(buf, sizeof(buf), "%ld", n);
            elem->set_attribute(int_attr, buf);
            if (canvas_dimension) dom_canvas_reset_context(elem_item);
            dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent, int_attr);
            return value;
        }

        // One generic string write for both kinds: STR and WRITE differ only in
        // who reads the attribute back, never in how the value is stored. The
        // row already carries the mapped attribute name, so the write needs no
        // second name lookup.
        const char* string_attr = nullptr;
        if (_is_string_reflected(elem, prop, &string_attr) ||
            _is_write_reflected(elem, prop, &string_attr)) {
            RootFrame roots(1);
            Rooted<Item> converted(roots, js_to_string(value));
            JS_RETURN_IF_ERROR(converted.get());
            dom_element_set_attribute_ns(elem, "", string_attr, dom_item_text_view(converted.get()));
            dom_cssom_owner_attribute_changed(elem, string_attr);
            // reflected writes must identify the attribute for observers and src preparation.
            dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent, string_attr);
            return value;
        }

        // <input>.type setter — lowercase, fall back to "text" for unknown.
        if (prop_id == JS_DOM_PROP_TYPE && _is_tag(elem, "input")) {
            const char* s = dom_to_attr_cstr(value);
            if (*s) {
                char buf[32];
                size_t len = str_copy(buf, sizeof(buf), s, strlen(s));
                str_lower_inplace(buf, len);
                elem->set_attribute("type", buf);
            } else {
                elem->set_attribute("type", "text");
            }
            dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent);
            return value;
        }
    }

    // Generic property set: arbitrary JS properties on DOM nodes are expandos.
    // Real attribute reflection is handled by the explicit reflected setters
    // above, and setAttribute() remains the DOM attribute mutation path.
    {
        RootFrame roots(2);
        Rooted<Item> prop_root(roots, prop_name);
        Rooted<Item> value_root(roots, value);
        const char* handler_name = fn_to_cstr(prop_root.get());
        if (handler_name && handler_name[0] == 'o' && handler_name[1] == 'n' &&
            handler_name[2] != '\0') {
            dom_store_event_attr_handler(elem, handler_name, value_root.get());
        } else {
            expando_set_property(elem, prop_root.get(), value_root.get());
        }
    }
    return value;
}

static Item dom_style_object(Item receiver) {
    if (dom_is_rule_style_decl(receiver) || dom_is_inline_style_item(receiver) ||
        dom_is_computed_style_item(receiver)) return receiver;
    if (dom_is_css_rule(receiver)) return dom_cssom_rule_get_style(receiver);
    DomElement* elem = (DomElement*)dom_unwrap_element(receiver);
    if (elem) return dom_get_inline_style_wrapper(elem);
    return dom_realm_active() ? dom_realm_get_name(receiver, "style") : ItemNull;
}

extern "C" Item dom_set_style_property(Item elem_item, Item prop_name, Item value) {
    RootFrame roots(4);
    Rooted<Item> receiver_root(roots, elem_item), property_root(roots, prop_name),
        value_root(roots, value), style_root(roots, dom_style_object(receiver_root.get()));
    // Native declarations use CSSOM directly: JS indexed assignment treats
    // custom names as expandos, which never updates the authored style/paint.
    if (dom_is_rule_style_decl(style_root.get()) || dom_is_inline_style_item(style_root.get()) ||
        dom_is_computed_style_item(style_root.get()) || !dom_realm_active())
        return dom_cssom_rule_decl_set_property(style_root.get(), property_root.get(), value_root.get());
    return dom_realm_set(style_root.get(), property_root.get(), value_root.get());
}

extern "C" Item dom_presentation_style_set_property(Item node_item, Item property, Item value) {
    RootFrame roots(3);
    Rooted<Item> node_root(roots, node_item);
    Rooted<Item> property_root(roots, property);
    Rooted<Item> value_root(roots, value);
    DomElement* element = (DomElement*)dom_unwrap_element(node_root.get());
    const char* name = fn_to_cstr(property_root.get());
    const char* text = fn_to_cstr(value_root.get());
    bool changed = false;
    bool accepted = element && dom_element_set_presentation_style(element, name, text, &changed);
    if (changed) {
        CssPropertyCode code = css_property_code_from_name(name);
        dom_mutation_notify(dom_style_mutation_kind(code), element, element->parent,
                            nullptr, nullptr, code);
    }
    return (Item){.item = b2it(accepted)};
}

extern "C" Item dom_presentation_style_clear(Item node_item) {
    DomElement* element = (DomElement*)dom_unwrap_element(node_item);
    if (!element) return (Item){.item = b2it(false)};
    if (dom_element_clear_presentation_style(element))
        dom_notify_mutation(DOM_JS_MUTATION_INLINE_STYLE, element, element->parent);
    return (Item){.item = b2it(true)};
}

extern "C" Item dom_get_style_property(Item elem_item, Item prop_name) {
    RootFrame roots(3);
    Rooted<Item> receiver_root(roots, elem_item), property_root(roots, prop_name),
        style_root(roots, dom_style_object(receiver_root.get()));
    if (dom_is_rule_style_decl(style_root.get()) || dom_is_inline_style_item(style_root.get()) ||
        dom_is_computed_style_item(style_root.get()) || !dom_realm_active())
        return dom_cssom_rule_decl_get_property(style_root.get(), property_root.get());
    return dom_realm_get(style_root.get(), property_root.get());
}

// open-name membership for style hosts: `in` answers from the CSS property
// table without invoking a getter (style VMaps have no ordinary shape)
extern "C" Item dom_style_css_has(Item style_item, Item prop_name) {
    return dom_cssom_decl_css_has(style_item, prop_name);
}

// ============================================================================
// Element Method Dispatcher
// ============================================================================

static void dom_set_number_property(Item object, const char* name,
                                       float value) {
    dom_realm_set_name(object, name, push_d((double)value));
}

extern "C" Item dom_make_rect_data(DomDocument* doc, double x, double y, double width, double height) {
    if (!doc || !doc->input) return ItemNull;
    MarkBuilder builder(doc->input);
    return builder.map()
        .put("x", x).put("y", y)
        .put("top", y).put("left", x)
        .put("right", x + width).put("bottom", y + height)
        .put("width", width).put("height", height)
        .final();
}

Item dom_make_rect_in(DomDocument* doc, double x, double y, double width, double height) {
    // A rect is a *result*, and building results through the JS object model
    // costs a realm: the shape allocation runs out of js_input's pool, so a
    // Lambda-only document faulted here rather than getting its geometry
    // (ESO81 -- getBoundingClientRect, getClientRects and the scroll state were
    // the last three published operations still crashing). With no realm the
    // same fields are built as a plain Lambda map out of the document's own
    // Input; a JS caller still gets the JS-shaped object below.
    if (!dom_realm_active() && doc && doc->input)
        return dom_make_rect_data(doc, x, y, width, height);
    Item rect = js_new_object();
    dom_realm_set_name(rect, "x", push_d(x));
    dom_realm_set_name(rect, "y", push_d(y));
    dom_realm_set_name(rect, "top", push_d(y));
    dom_realm_set_name(rect, "left", push_d(x));
    dom_realm_set_name(rect, "right", push_d(x + width));
    dom_realm_set_name(rect, "bottom", push_d(y + height));
    dom_realm_set_name(rect, "width", push_d(width));
    dom_realm_set_name(rect, "height", push_d(height));
    return rect;
}

Item dom_make_rect(double x, double y, double width, double height) {
    return dom_make_rect_in(nullptr, x, y, width, height);
}

JS_FORWARD_STATIC_ITEM(dom_make_rect_object,
    (float x, float y, float width, float height),
    dom_make_rect, ((double)x, (double)y, (double)width, (double)height))

// Same rect, but with the document that owns it, so the realm-free path above
// has an allocator. Element and range geometry always know their document.
static Item dom_make_rect_object_in(DomDocument* doc, float x, float y,
                                    float width, float height) {
    return dom_make_rect_in(doc, (double)x, (double)y, (double)width, (double)height);
}

static float dom_svg_number(Item value, float fallback) {
    Item numeric = js_to_number(value);
    TypeId type = get_type_id(numeric);
    if (type == LMD_TYPE_FLOAT) return (float)it2d(numeric);
    if (type == LMD_TYPE_INT || type == LMD_TYPE_INT64) return (float)it2i(numeric);
    return fallback;
}

static RdtMatrix dom_svg_matrix_from_item(Item item) {
    RootFrame roots(1);
    Rooted<Item> object(roots, item);
    RdtMatrix matrix = rdt_matrix_identity();
    matrix.e11 = dom_svg_number(dom_realm_get_cstr(object.get(), "a"), 1.0f);
    matrix.e21 = dom_svg_number(dom_realm_get_cstr(object.get(), "b"), 0.0f);
    matrix.e12 = dom_svg_number(dom_realm_get_cstr(object.get(), "c"), 0.0f);
    matrix.e22 = dom_svg_number(dom_realm_get_cstr(object.get(), "d"), 1.0f);
    matrix.e13 = dom_svg_number(dom_realm_get_cstr(object.get(), "e"), 0.0f);
    matrix.e23 = dom_svg_number(dom_realm_get_cstr(object.get(), "f"), 0.0f);
    return matrix;
}

static Item dom_svg_make_matrix_with_interface(RdtMatrix matrix,
                                                   const char* interface_name);
JS_FORWARD_STATIC_ITEM(dom_svg_make_matrix, (RdtMatrix matrix), dom_svg_make_matrix_with_interface, (matrix, "SVGMatrix"))

enum JsSvgMatrixOperation {
    JS_SVG_MATRIX_MULTIPLY,
    JS_SVG_MATRIX_INVERSE,
    JS_SVG_MATRIX_TRANSLATE,
    JS_SVG_MATRIX_SCALE,
    JS_SVG_MATRIX_ROTATE,
    JS_SVG_MATRIX_FLIP_X,
    JS_SVG_MATRIX_FLIP_Y,
};

static Item dom_svg_matrix_operation(Item callee, Item this_value, Item* args,
                                        int argc, uint64_t* result_home) {
    (void)this_value;
    (void)result_home;
    JsFunction* fn = (JsFunction*)callee.function;
    JsSvgMatrixOperation operation = fn
        ? (JsSvgMatrixOperation)js_fn_native(fn)->target.bits : JS_SVG_MATRIX_INVERSE;
    Item arg0 = argc > 0 ? args[0] : make_js_undefined();
    Item arg1 = argc > 1 ? args[1] : make_js_undefined();
    RdtMatrix matrix = dom_svg_matrix_from_item(dom_realm_receiver());
    switch (operation) {
    case JS_SVG_MATRIX_MULTIPLY: {
        RdtMatrix right = dom_svg_matrix_from_item(arg0);
        return dom_svg_make_matrix(rdt_matrix_multiply(&matrix, &right));
    }
    case JS_SVG_MATRIX_INVERSE: {
        RdtMatrix inverse = {};
        if (!rdt_matrix_inverse(&matrix, &inverse))
            return dom_raise_type_error("SVGMatrix is not invertible");
        return dom_svg_make_matrix(inverse);
    }
    case JS_SVG_MATRIX_TRANSLATE: {
        RdtMatrix translation = rdt_matrix_translate(dom_svg_number(arg0, 0.0f),
                                                      dom_svg_number(arg1, 0.0f));
        return dom_svg_make_matrix(rdt_matrix_multiply(&matrix, &translation));
    }
    case JS_SVG_MATRIX_SCALE: {
        float value = dom_svg_number(arg0, 1.0f);
        RdtMatrix scale = {value, 0, 0, 0, value, 0, 0, 0, 1};
        return dom_svg_make_matrix(rdt_matrix_multiply(&matrix, &scale));
    }
    case JS_SVG_MATRIX_ROTATE: {
        float radians = dom_svg_number(arg0, 0.0f) * 0.01745329251994329577f;
        float cosine = cosf(radians);
        float sine = sinf(radians);
        RdtMatrix rotation = {cosine, -sine, 0, sine, cosine, 0, 0, 0, 1};
        return dom_svg_make_matrix(rdt_matrix_multiply(&matrix, &rotation));
    }
    case JS_SVG_MATRIX_FLIP_X: {
        RdtMatrix flip = {-1, 0, 0, 0, 1, 0, 0, 0, 1};
        return dom_svg_make_matrix(rdt_matrix_multiply(&matrix, &flip));
    }
    case JS_SVG_MATRIX_FLIP_Y: {
        RdtMatrix flip = {1, 0, 0, 0, -1, 0, 0, 0, 1};
        return dom_svg_make_matrix(rdt_matrix_multiply(&matrix, &flip));
    }
    }
    return ItemNull;
}

static Item dom_svg_make_matrix_with_interface(RdtMatrix matrix,
                                                   const char* interface_name) {
    // keep the matrix rooted while installing methods (D6.3.3).
    RootFrame roots(1);
    Rooted<Item> result_root(roots, js_new_object());
    Item result = result_root.get();
    dom_set_number_property(result, "a", matrix.e11);
    dom_set_number_property(result, "b", matrix.e21);
    dom_set_number_property(result, "c", matrix.e12);
    dom_set_number_property(result, "d", matrix.e22);
    dom_set_number_property(result, "e", matrix.e13);
    dom_set_number_property(result, "f", matrix.e23);
    dom_realm_set_cstr(result, "multiply", js_new_native_payload_function(dom_svg_matrix_operation,
            JS_SVG_MATRIX_MULTIPLY, 1));
    dom_realm_set_cstr(result, "inverse", js_new_native_payload_function(dom_svg_matrix_operation,
            JS_SVG_MATRIX_INVERSE, 0));
    dom_realm_set_cstr(result, "translate", js_new_native_payload_function(dom_svg_matrix_operation,
            JS_SVG_MATRIX_TRANSLATE, 2));
    dom_realm_set_cstr(result, "scale", js_new_native_payload_function(dom_svg_matrix_operation,
            JS_SVG_MATRIX_SCALE, 1));
    dom_realm_set_cstr(result, "rotate", js_new_native_payload_function(dom_svg_matrix_operation,
            JS_SVG_MATRIX_ROTATE, 1));
    dom_realm_set_cstr(result, "flipX", js_new_native_payload_function(dom_svg_matrix_operation,
            JS_SVG_MATRIX_FLIP_X, 0));
    dom_realm_set_cstr(result, "flipY", js_new_native_payload_function(dom_svg_matrix_operation,
            JS_SVG_MATRIX_FLIP_Y, 0));
    dom_realm_apply_prototype(result, interface_name);
    return result;
}
JS_FORWARD_STATIC_ITEM(dom_svg_create_matrix, (void), dom_svg_make_matrix, (rdt_matrix_identity()))

static DomElement* dom_svg_owner_from_value(Item value) {
    Item owner = dom_realm_get_cstr(value, "__lambda_svg_owner");
    return (DomElement*)dom_unwrap_element(owner);
}

static void dom_svg_set_transform_attribute(DomElement* elem, RdtMatrix matrix) {
    if (!elem) return;
    char text[192];
    snprintf(text, sizeof(text), "matrix(%g %g %g %g %g %g)",
             (double)matrix.e11, (double)matrix.e21, (double)matrix.e12,
             (double)matrix.e22, (double)matrix.e13, (double)matrix.e23);
    // SVGTransformList mutations must update the backing attribute; otherwise
    // later CTM reads and renderer traversal observe a stale transform.
    elem->set_attribute("transform", text);
    dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent);
}

static Item dom_svg_transform_set_matrix(Item matrix_item) {
    Item transform = dom_realm_receiver();
    dom_realm_set_cstr(transform, "matrix", dom_svg_make_matrix(dom_svg_matrix_from_item(matrix_item)));
    return ItemNull;
}

static Item dom_svg_transform_set_translate(Item x, Item y) {
    RdtMatrix matrix = rdt_matrix_translate(dom_svg_number(x, 0.0f),
                                             dom_svg_number(y, 0.0f));
    return dom_svg_transform_set_matrix(dom_svg_make_matrix(matrix));
}

static Item dom_svg_transform_set_scale(Item scale) {
    float value = dom_svg_number(scale, 1.0f);
    RdtMatrix matrix = {value, 0, 0, 0, value, 0, 0, 0, 1};
    return dom_svg_transform_set_matrix(dom_svg_make_matrix(matrix));
}

static Item dom_svg_transform_set_rotate(Item angle, Item cx, Item cy) {
    float radians = dom_svg_number(angle, 0.0f) * 0.01745329251994329577f;
    float center_x = dom_svg_number(cx, 0.0f);
    float center_y = dom_svg_number(cy, 0.0f);
    float cosine = cosf(radians);
    float sine = sinf(radians);
    RdtMatrix rotation = {cosine, -sine, 0, sine, cosine, 0, 0, 0, 1};
    RdtMatrix before = rdt_matrix_translate(-center_x, -center_y);
    RdtMatrix after = rdt_matrix_translate(center_x, center_y);
    RdtMatrix rotated = rdt_matrix_multiply(&rotation, &before);
    RdtMatrix matrix = rdt_matrix_multiply(&after, &rotated);
    return dom_svg_transform_set_matrix(dom_svg_make_matrix(matrix));
}

static Item dom_svg_make_transform(Item matrix) {
    Item transform = js_new_object();
    dom_realm_set_cstr(transform, "matrix", dom_svg_make_matrix(dom_svg_matrix_from_item(matrix)));
    dom_realm_set_cstr(transform, "type", (Item){.item = i2it(1)});
    dom_realm_set_native(transform, js_string_key("setMatrix"), dom_svg_transform_set_matrix);
    dom_realm_set_native(transform, js_string_key("setTranslate"), dom_svg_transform_set_translate);
    dom_realm_set_native(transform, js_string_key("setScale"), dom_svg_transform_set_scale);
    dom_realm_set_native(transform, js_string_key("setRotate"), dom_svg_transform_set_rotate);
    dom_realm_apply_prototype(transform, "SVGTransform");
    return transform;
}
JS_FORWARD_STATIC_ITEM(dom_svg_create_transform, (void), dom_svg_make_transform, (dom_svg_make_matrix(rdt_matrix_identity())))
JS_FORWARD_STATIC_ITEM(dom_svg_create_transform_from_matrix, (Item matrix), dom_svg_make_transform, (matrix))

static Item dom_svg_transform_list_count_get(void) {
    DomElement* elem = dom_svg_owner_from_value(dom_realm_receiver());
    const char* value = elem ? elem->get_attribute("transform") : nullptr;
    return (Item){.item = i2it(value && value[0] ? 1 : 0)};
}

static Item dom_svg_transform_list_clear(void) {
    DomElement* elem = dom_svg_owner_from_value(dom_realm_receiver());
    if (elem) {
        elem->set_attribute("transform", "");
        dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem, elem->parent);
    }
    return ItemNull;
}

static Item dom_svg_transform_list_append(Item transform) {
    DomElement* elem = dom_svg_owner_from_value(dom_realm_receiver());
    Item matrix = dom_realm_get_cstr(transform, "matrix");
    if (elem && matrix.item != ITEM_NULL && !is_js_undefined(matrix)) {
        dom_svg_set_transform_attribute(elem, dom_svg_matrix_from_item(matrix));
    }
    return transform;
}

static Item dom_svg_transform_list_consolidate(void) {
    DomElement* elem = dom_svg_owner_from_value(dom_realm_receiver());
    if (!elem || !elem->get_attribute("transform")) return ItemNull;
    return dom_svg_make_transform(
        dom_svg_make_matrix(dom_svg_transform_from_element(elem)));
}

static Item dom_svg_transform_list_get_item(Item index) {
    if (dom_svg_number(index, -1.0f) != 0.0f) return ItemNull;
    return dom_svg_transform_list_consolidate();
}

static Item dom_svg_transform_list_initialize(Item transform) {
    dom_svg_transform_list_clear();
    return dom_svg_transform_list_append(transform);
}

static Item dom_svg_get_transform_list(DomElement* elem) {
    Item list = js_new_object();
    dom_realm_set_cstr(list, "__lambda_svg_owner", dom_wrap_element(elem));
    dom_realm_install_accessor(list, js_string_key("numberOfItems"),
        dom_realm_new_function(dom_svg_transform_list_count_get), ItemNull,
        JSPD_NON_ENUMERABLE);
    dom_realm_set_native(list, js_string_key("clear"), dom_svg_transform_list_clear);
    dom_realm_set_native(list, js_string_key("appendItem"), dom_svg_transform_list_append);
    dom_realm_set_native(list, js_string_key("initialize"), dom_svg_transform_list_initialize);
    dom_realm_set_native(list, js_string_key("consolidate"), dom_svg_transform_list_consolidate);
    dom_realm_set_native(list, js_string_key("getItem"), dom_svg_transform_list_get_item);
    Item animated = js_new_object();
    dom_realm_set_cstr(animated, "baseVal", list);
    dom_realm_set_cstr(animated, "animVal", list);
    return animated;
}

static Item dom_svg_class_name_get_base_val(void) {
    DomElement* elem = dom_svg_owner_from_value(dom_realm_receiver());
    StrView class_name = elem ? elem->get_attribute_view("class") : StrView{};
    return class_name.str ? dom_string_from_view(class_name) : js_name_item("");
}

static Item dom_svg_class_name_set_base_val(Item value) {
    DomElement* elem = dom_svg_owner_from_value(dom_realm_receiver());
    if (elem) JS_RETURN_IF_ERROR(dom_core_set_attribute(dom_wrap_element(elem), js_name_item("class"), value));
    return value;
}

static Item dom_svg_get_animated_class_name(DomElement* elem) {
    Item animated = js_new_object();
    dom_realm_set_cstr(animated, "__lambda_svg_owner", dom_wrap_element(elem));
    dom_realm_install_accessor(animated, js_string_key("baseVal"),
        dom_realm_new_function(dom_svg_class_name_get_base_val),
        dom_realm_new_function(dom_svg_class_name_set_base_val),
        JSPD_NON_ENUMERABLE);
    dom_realm_install_accessor(animated, js_string_key("animVal"),
        dom_realm_new_function(dom_svg_class_name_get_base_val), ItemNull,
        JSPD_NON_ENUMERABLE);
    return animated;
}

static Item dom_svg_make_point(float x, float y, const char* interface_name);

static Item dom_svg_point_matrix_transform(Item matrix_item) {
    Item point_item = dom_realm_receiver();
    float x = dom_svg_number(dom_realm_get_cstr(point_item, "x"), 0.0f);
    float y = dom_svg_number(dom_realm_get_cstr(point_item, "y"), 0.0f);
    RdtMatrix matrix = dom_svg_matrix_from_item(matrix_item);
    float transformed_x = 0.0f;
    float transformed_y = 0.0f;
    rdt_matrix_transform_point(&matrix, x, y, &transformed_x, &transformed_y);
    return dom_svg_make_point(transformed_x, transformed_y, "DOMPoint");
}

static Item dom_svg_make_point(float x, float y, const char* interface_name) {
    Item result = js_new_object();
    dom_set_number_property(result, "x", x);
    dom_set_number_property(result, "y", y);
    dom_set_number_property(result, "z", 0.0f);
    dom_set_number_property(result, "w", 1.0f);
    dom_realm_set_native(result, js_string_key("matrixTransform"), dom_svg_point_matrix_transform);
    dom_realm_apply_prototype(result, interface_name);
    return result;
}
JS_FORWARD_STATIC_ITEM(dom_svg_create_point, (void), dom_svg_make_point, (0.0f, 0.0f, "SVGPoint"))

extern "C" Item dom_point_constructor(Item x, Item y, Item z, Item w) {
    Item result = dom_svg_make_point(dom_svg_number(x, 0.0f),
                                        dom_svg_number(y, 0.0f), "DOMPoint");
    dom_set_number_property(result, "z", dom_svg_number(z, 0.0f));
    dom_set_number_property(result, "w", dom_svg_number(w, 1.0f));
    return result;
}

static const struct {
    const char* coefficient;
    const char* alias;
} dom_matrix_2d_members[] = {
    {"a", "m11"}, {"b", "m12"}, {"c", "m21"},
    {"d", "m22"}, {"e", "m41"}, {"f", "m42"},
};

static Item dom_matrix_2d_alias(Item callee, Item receiver, Item* args, int argc, uint64_t*) {
    uint64_t index = js_fn_native((JsFunction*)callee.function)->target.bits;
    const char* name = dom_matrix_2d_members[index].coefficient;
    if (!argc) return dom_realm_get_name(receiver, name);
    RootFrame roots(2);
    Rooted<Item> target(roots, receiver);
    Rooted<Item> value(roots, js_to_number(args[0]));
    return item_is_error(value.get()) ? value.get() : dom_realm_set_name(target.get(), name, value.get());
}

static Item dom_matrix_2d_is_identity(void) {
    RdtMatrix matrix = dom_svg_matrix_from_item(dom_realm_receiver());
    bool identity = matrix.e11 == 1.0f && matrix.e22 == 1.0f &&
        matrix.e12 == 0.0f && matrix.e21 == 0.0f && matrix.e13 == 0.0f && matrix.e23 == 0.0f;
    return Item{.item = b2it(identity)};
}

static Item dom_matrix_2d_is_2d(void) { return Item{.item = b2it(true)}; }

void dom_install_matrix_2d_members(Item prototype) {
    RootFrame roots(3);
    Rooted<Item> owner(roots, prototype);
    Rooted<Item> getter(roots, ItemNull);
    Rooted<Item> setter(roots, ItemNull);
    // Long coefficient names are writable aliases of the six affine entries.
    for (size_t i = 0; i < sizeof(dom_matrix_2d_members) / sizeof(dom_matrix_2d_members[0]); i++) {
        getter.set(js_new_native_payload_function(dom_matrix_2d_alias, i, 0));
        setter.set(js_new_native_payload_function(dom_matrix_2d_alias, i, 1));
        dom_realm_install_accessor(owner.get(), js_name_item(dom_matrix_2d_members[i].alias),
            getter.get(), setter.get(), 0);
    }
    getter.set(dom_realm_new_function(dom_matrix_2d_is_identity));
    dom_realm_install_accessor(owner.get(), js_name_item("isIdentity"), getter.get(), ItemNull, 0);
    getter.set(dom_realm_new_function(dom_matrix_2d_is_2d));
    dom_realm_install_accessor(owner.get(), js_name_item("is2D"), getter.get(), ItemNull, 0);
}

Item dom_create_matrix_2d(const float* coefficients) {
    RdtMatrix matrix = {coefficients[0], coefficients[2], coefficients[4],
                        coefficients[1], coefficients[3], coefficients[5],
                        0.0f, 0.0f, 1.0f};
    return dom_svg_make_matrix_with_interface(matrix, "DOMMatrix");
}

extern "C" Item dom_matrix_constructor(Item init) {
    if (get_type_id(init) == LMD_TYPE_ARRAY && js_array_length(init) >= 6) {
        const float defaults[] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
        RootFrame roots(1);
        Rooted<Item> values(roots, init);
        float coefficients[6];
        for (int i = 0; i < 6; i++) {
            coefficients[i] = dom_svg_number(js_elements_get_int(values.get(), i), defaults[i]);
        }
        return dom_create_matrix_2d(coefficients);
    }
    RdtMatrix matrix = get_type_id(init) == LMD_TYPE_MAP
        ? dom_svg_matrix_from_item(init) : rdt_matrix_identity();
    return dom_svg_make_matrix_with_interface(matrix, "DOMMatrix");
}

static Item dom_svg_get_bbox_for_element(DomElement* elem) {
    DomSvgSourceScope animation_sources(elem ? elem->doc : nullptr);
    SvgGeometryBounds bounds = dom_svg_bounds_for_element(elem);
    if (!bounds.valid) return dom_make_rect_object(0.0f, 0.0f, 0.0f, 0.0f);
    return dom_make_rect_object(bounds.left, bounds.top,
                                   bounds.right - bounds.left,
                                   bounds.bottom - bounds.top);
}

static DomElement* dom_svg_element_from_document_point_walk(DomNode* node,
                                                                float x, float y) {
    if (!node || !node->is_element()) return nullptr;
    DomElement* elem = node->as_element();
    for (DomNode* child = elem->last_child; child; child = child->prev_sibling) {
        if (!child->is_element()) continue;
        DomElement* child_elem = child->as_element();
        if (dom_svg_tag_is(child_elem, "svg")) {
            DomElement* hit = (DomElement*)dom_svg_element_from_point(child_elem, x, y);
            if (hit) return hit;
        }
        DomElement* hit = dom_svg_element_from_document_point_walk(child, x, y);
        if (hit) return hit;
    }
    return nullptr;
}

extern "C" void* dom_document_svg_element_from_point(void* doc_ptr,
                                                          float x, float y) {
    DomDocument* doc = (DomDocument*)doc_ptr;
    if (!doc || !doc->root || !dom_has_committed_geometry_snapshot(doc)) {
        return nullptr;
    }
    return dom_svg_element_from_document_point_walk((DomNode*)doc->root, x, y);
}

static DomElement* dom_offset_parent_element(DomElement* elem) {
    if (!elem) return nullptr;
    bool static_position = !elem->position || dom_engine_position_property(elem)->position == CSS_VALUE_STATIC;
    DomNode* p = elem->parent;
    while (p) {
        if (p->is_element()) {
            DomElement* pe = p->as_element();
            if (pe->tag_name() && str_icmp_cstr(pe->tag_name(), "body") == 0)
                return pe;
            // CSSOM View §7: table ancestors are offset parents only for static elements.
            if (static_position && pe->tag_name() &&
                (str_icmp_cstr(pe->tag_name(), "table") == 0 ||
                 str_icmp_cstr(pe->tag_name(), "td") == 0 ||
                 str_icmp_cstr(pe->tag_name(), "th") == 0)) {
                return pe;
            }
            if (pe->position && dom_engine_position_property(pe)->position != CSS_VALUE_STATIC)
                return pe;
        }
        p = p->parent;
    }
    return nullptr;
}

static RdtLogicalPoint dom_node_document_origin(DomNode* node) {
    RdtLogicalPoint point = {};
    dom_engine_node_document_origin(node, &point.x, &point.y);
    return point;
}

static int64_t dom_offset_coordinate(DomElement* elem, bool x_axis) {
    if (!elem) return 0;
    RdtLogicalPoint origin = dom_node_document_origin(
        static_cast<View*>(elem));
    float value = x_axis ? origin.x : origin.y;

    DomElement* offset_parent = dom_offset_parent_element(elem);
    if (offset_parent) {
        if (!offset_parent->tag_name() ||
            str_icmp_cstr(offset_parent->tag_name(), "body") != 0) {
            RdtLogicalPoint parent_origin = dom_node_document_origin(
                static_cast<View*>(offset_parent));
            value -= x_axis ? parent_origin.x : parent_origin.y;
            // CSSOM View measures from the offset parent's padding edge.
            const BoundaryProp* boundary = dom_engine_boundary_property(offset_parent);
            if (boundary && boundary->border)
                value -= x_axis ? boundary->border->width.left : boundary->border->width.top;
        }
    }
    return (int64_t)value;
}

static bool dom_element_from_point_skips_subtree(DomElement* elem) {
    if (!elem || !elem->tag_name()) return false;
    // fallback geometry must not resurrect a subtree rejected by the engine's face test.
    if (dom_node_is_inert(elem) || dom_engine_hit_test_skips_subtree(elem)) return true;
    return _is_tag(elem, "head") ||
        _is_tag(elem, "style") ||
        _is_tag(elem, "script") ||
        _is_tag(elem, "title") ||
        _is_tag(elem, "meta") ||
        _is_tag(elem, "link") ||
        _is_tag(elem, "base") ||
        _is_tag(elem, "noscript") ||
        _is_tag(elem, "template");
}

static float dom_shadow_node_synthetic_width(DomNode* node) {
    if (!node) return 0.0f;
    if (node->is_text()) {
        DomText* text = node->as_text();
        return text && text->length > 0 ? (float)text->length : 0.0f;
    }
    if (!node->is_element()) return 0.0f;
    int64_t width = dom_headless_dimension(node->as_element(), true);
    return width > 0 ? (float)width : 1.0f;
}

static float dom_shadow_node_synthetic_height(DomNode* node) {
    if (!node) return 0.0f;
    if (node->is_text()) {
        DomText* text = node->as_text();
        return text && text->length > 0 ? 1.0f : 0.0f;
    }
    if (!node->is_element()) return 0.0f;
    int64_t height = dom_headless_dimension(node->as_element(), false);
    return height > 0 ? (float)height : 1.0f;
}
JS_FORWARD_STATIC_EXPRESSION(bool, dom_is_document_fragment_element, (DomElement* elem), (elem && elem->tag_name() && strcmp(elem->tag_name(), "#document-fragment") == 0))

static DomElement* dom_shadow_element_from_point_walk(DomNode* node,
                                                         float abs_x,
                                                         float abs_y,
                                                         float px,
                                                         float py) {
    if (!node) return nullptr;
    float node_x = abs_x + node->x;
    float node_y = abs_y + node->y;

    if (node->is_text()) {
        if (view_geometry_rect_contains_point(
                {node_x, node_y, dom_shadow_node_synthetic_width(node),
                 dom_shadow_node_synthetic_height(node)}, {px, py}) &&
            node->parent && node->parent->is_element()) {
            return node->parent->as_element();
        }
        return nullptr;
    }
    if (!node->is_element()) return nullptr;

    DomElement* elem = node->as_element();
    if (dom_element_from_point_skips_subtree(elem)) return nullptr;

    DomElement* best = nullptr;
    float child_x = node_x;
    for (DomNode* child = elem->first_child; child; child = child->next_sibling) {
        DomElement* hit = dom_shadow_element_from_point_walk(child, child_x,
            node_y, px, py);
        if (hit) best = hit;
        child_x += dom_shadow_node_synthetic_width(child);
    }
    if (best) return best;
    if (dom_is_document_fragment_element(elem)) return nullptr;

    return view_geometry_rect_contains_point(
        {node_x, node_y, dom_shadow_node_synthetic_width(node),
         dom_shadow_node_synthetic_height(node)}, {px, py}) ? elem : nullptr;
}

static DomElement* dom_element_from_point_walk(DomNode* node,
                                                  float abs_x,
                                                  float abs_y,
                                                  float px,
                                                  float py) {
    if (!node || !node->view_type) return nullptr;
    float node_x = abs_x + node->x;
    float node_y = abs_y + node->y;

    if (node->is_text()) {
        return dom_engine_text_contains_point(node, px, py, abs_x, abs_y) &&
            node->parent && node->parent->is_element()
            ? node->parent->as_element() : nullptr;
    }
    if (!node->is_element()) return nullptr;

    DomElement* elem = node->as_element();
    if (dom_element_from_point_skips_subtree(elem)) return nullptr;
    if (elem->tag_name() && str_icmp_cstr(elem->tag_name(), "svg") == 0) {
        // SVG's geometry walker is authoritative: falling through to the DOM
        // layout box would resurrect elements rejected by pointer-events.
        return (DomElement*)dom_svg_element_from_point(elem, px, py);
    }
    if (elem->shadow_root_element()) {
        DomElement* shadow_hit = dom_shadow_element_from_point_walk(
            (DomNode*)elem->shadow_root_element(), node_x, node_y, px, py);
        if (shadow_hit) return shadow_hit;
    }

    RdtLogicalPoint child_origin = {};
    dom_engine_child_content_origin(node, abs_x, abs_y, &child_origin.x, &child_origin.y);

    for (DomNode* child = elem->last_child; child; child = child->prev_sibling) {
        DomElement* hit = dom_element_from_point_walk(
            child, child_origin.x, child_origin.y, px, py);
        if (hit) return hit;
    }

    float hit_width = node->width;
    float hit_height = node->height;
    if (dom_is_editing_host(elem)) {
        if (hit_width <= 0.0f) {
            hit_width = (float)dom_headless_dimension(elem, true);
        }
        if (hit_height <= 0.0f) {
            hit_height = (float)dom_headless_dimension(elem, false);
        }
    }

    return view_geometry_rect_contains_point(
        {node_x, node_y, hit_width, hit_height}, {px, py}) ? elem : nullptr;
}

static DomElement* dom_shadow_element_from_document_point_walk(DomNode* node,
                                                                  float px,
                                                                  float py) {
    if (!node || !node->is_element()) return nullptr;
    DomElement* elem = node->as_element();
    if (dom_element_from_point_skips_subtree(elem)) return nullptr;

    for (DomNode* child = elem->last_child; child; child = child->prev_sibling) {
        DomElement* hit = dom_shadow_element_from_document_point_walk(child,
            px, py);
        if (hit) return hit;
    }
    if (!elem->shadow_root_element()) return nullptr;

    RdtLogicalPoint host = {};
    dom_engine_element_viewport_origin(elem, &host.x, &host.y);
    DomElement* hit = dom_shadow_element_from_point_walk((DomNode*)elem->shadow_root_element(),
        host.x, host.y, px, py);
    if (hit) return hit;
    if (host.x != 0.0f || host.y != 0.0f) {
        // Shadow descendants in headless editing tests expose synthetic
        // offsetLeft/offsetTop before Radiant has real shadow layout boxes.
        return dom_shadow_element_from_point_walk(
            (DomNode*)elem->shadow_root_element(), 0.0f, 0.0f, px, py);
    }
    return nullptr;
}

static Item dom_document_element_from_point(DomDocument* doc,
                                               Item x_arg,
                                               Item y_arg);

JS_FORWARD_STATIC_EXPRESSION(float, dom_item_to_float, (Item value),
    dom_svg_number(value, 0.0f))
JS_FORWARD_STATIC_ITEM(dom_float_item, (float value), js_make_number, ((double)value))

static Item dom_make_plain_boundary_object(DomBoundary boundary) {
    if (!boundary.node) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> node(roots, dom_wrap_element(boundary.node));
    static const char* const keys[] = { "node", "offset" };
    Item values[] = { node.get(), (Item){.item = i2it((int64_t)boundary.offset)} };
    return dom_result_map((DomDocument*)dom_document_from_item(node.get()), keys, values, 2);
}

static Item dom_make_boundary_object(DomBoundary boundary) {
    RootFrame roots(1);
    Rooted<Item> out(roots, dom_make_plain_boundary_object(boundary));
    // Lambda hit tests need plain boundaries; JS adds its click-selection hints.
    if (get_type_id(out.get()) != LMD_TYPE_MAP || !dom_realm_active()) return out.get();

    DomBoundary all_start;
    DomBoundary all_end;
    if (dom_selection_user_select_all_range_for_node(boundary.node,
            &all_start, &all_end)) {
        dom_realm_set_cstr(out.get(), "selectAllStart", dom_make_plain_boundary_object(all_start));
        dom_realm_set_cstr(out.get(), "selectAllEnd", dom_make_plain_boundary_object(all_end));
    }
    DomBoundary triple_start;
    DomBoundary triple_end;
    if (dom_selection_triple_click_range_for_node(boundary.node,
            &triple_start, &triple_end)) {
        dom_realm_set_cstr(out.get(), "tripleClickStart", dom_make_plain_boundary_object(triple_start));
        dom_realm_set_cstr(out.get(), "tripleClickEnd", dom_make_plain_boundary_object(triple_end));
    }
    return out.get();
}

static bool dom_boundary_inside_text_control(DomBoundary boundary) {
    for (DomNode* node = boundary.node; node; node = node->parent) {
        if (node->is_element() && tc_is_text_control_elem(node->as_element())) {
            return true;
        }
    }
    return false;
}

static Item dom_boundary_from_point(DomElement* elem,
                                       Item x_arg,
                                       Item y_arg,
                                       Item behavior_arg) {
    if (!elem || !elem->doc || !_js_current_ui_context ||
        !dom_has_committed_geometry_snapshot(elem->doc) ||
        !elem->doc->view_tree || !elem->doc->view_tree->root) {
        return ItemNull;
    }

    float x = dom_item_to_float(x_arg);
    float y = dom_item_to_float(y_arg);
    EditingSurface surface;
    if (editing_surface_from_target(static_cast<View*>(elem), &surface) &&
        editing_surface_is_rich(&surface)) {
        EditingBoundary hit;
        editing_boundary_clear(&hit);
        EditingPointBehavior behavior = EDITING_POINT_BEHAVIOR_DEFAULT;
        const char* behavior_text = fn_to_cstr(behavior_arg);
        if (behavior_text && str_icmp_cstr(behavior_text, "mac") == 0) {
            behavior = EDITING_POINT_BEHAVIOR_MAC;
        }
        if (editing_geometry_hit_test_boundary(_js_current_ui_context,
                elem->doc->view_tree->root, &surface, x, y,
                EDITING_CLAMP_SKIP_TEXT_CONTROLS, &hit, behavior) &&
            hit.kind == EDITING_BOUNDARY_DOM &&
            hit.dom.node) {
            return dom_make_boundary_object(hit.dom);
        }
        // an editor-scoped query must never return a different surface's text.
        return ItemNull;
    }

    DomBoundary boundary = dom_hit_test_to_boundary(
        elem->doc->view_tree->root, x, y);
    if (!boundary.node || dom_boundary_inside_text_control(boundary)) {
        return ItemNull;
    }
    return dom_make_boundary_object(boundary);
}

extern "C" void* dom_document_element_from_point_native(void* doc_ptr,
                                                            float x, float y) {
    DomDocument* doc = (DomDocument*)doc_ptr;
    if (!doc) return nullptr;
    // elementFromPoint is a CSSOM View read, so it must not inspect boxes from
    // before a synchronous script mutation in the current event turn.
    dom_ensure_geometry_snapshot(doc);
    if (!dom_has_committed_geometry_snapshot(doc) ||
        !doc->view_tree || !doc->view_tree->root) {
        return nullptr;
    }

    // The engine's target picker owns paint-order, positioned descendants and
    // pointer-events policy; use it so elementFromPoint agrees with input.
    DomElement* engine_hit = (DomElement*)dom_engine_element_from_point(doc, x, y);
    if (engine_hit) return engine_hit;

    DomElement* shadow_hit = dom_shadow_element_from_document_point_walk(
        static_cast<DomNode*>(doc->root), x, y);
    if (shadow_hit) return shadow_hit;

    return dom_element_from_point_walk(
        static_cast<DomNode*>(doc->view_tree->root),
        0.0f, 0.0f, x, y);
}

static Item dom_document_element_from_point(DomDocument* doc,
                                               Item x_arg,
                                               Item y_arg) {
    if (!doc || !_js_current_ui_context) return ItemNull;
    float x = dom_item_to_float(x_arg);
    float y = dom_item_to_float(y_arg);
    DomElement* hit = (DomElement*)dom_document_element_from_point_native(doc, x, y);
    return hit ? dom_wrap_element(hit) : ItemNull;
}
JS_FORWARD_ITEM(dom_document_element_from_point_bridge, (void* doc_ptr,                                                           Item x_arg,                                                           Item y_arg), dom_document_element_from_point, ((DomDocument*)doc_ptr, x_arg, y_arg))

static Item dom_text_control_caret_bounds(DomElement* elem) {
    if (!elem || !tc_is_text_control_elem(elem) || !_js_current_ui_context) {
        return ItemNull;
    }

    DocState* state = elem->doc ? elem->doc->state : dom_current_state();
    if (!state && elem->doc) {
        state = dom_engine_document_ensure_state(elem->doc,
            "dom_text_control_caret_bounds");
    }

    tc_ensure_init(elem);
    FormControlProp* form = elem->form_storage();
    if (!form) return ItemNull;

    uint32_t start_u16 = 0;
    uint32_t end_u16 = 0;
    uint8_t direction = 0;
    form_control_get_selection(state, static_cast<View*>(elem),
        &start_u16, &end_u16, &direction);
    uint32_t focus_u16 = direction == 2 ? start_u16 : end_u16;

    const char* value = form->current_value ? form->current_value : form->value;
    uint32_t value_len = form->current_value_len;
    uint32_t focus_utf8 = tc_utf16_to_utf8_offset(value ? value : "",
        value_len, focus_u16);

    EditingCaretRect rect;
    editing_caret_rect_clear(&rect);
    if (!editing_geometry_text_control_caret_rect(_js_current_ui_context,
            elem, focus_utf8, &rect) || !rect.valid) {
        return ItemNull;
    }
    return dom_make_rect_object(rect.x, rect.y, rect.width, rect.height);
}

static Item dom_text_control_boundary_from_point(DomElement* elem,
                                                    Item x_arg,
                                                    Item y_arg) {
    if (!elem || !tc_is_text_control_elem(elem) || !_js_current_ui_context ||
        !elem->doc || !dom_has_committed_geometry_snapshot(elem->doc)) {
        return ItemNull;
    }

    EditingBoundary hit;
    editing_boundary_clear(&hit);
    if (!editing_geometry_text_control_boundary_from_point(
            _js_current_ui_context, elem, dom_item_to_float(x_arg),
            dom_item_to_float(y_arg), &hit) ||
        hit.kind != EDITING_BOUNDARY_TEXT_CONTROL) {
        return ItemNull;
    }

    tc_ensure_init(elem);
    FormControlProp* form = elem->form_storage();
    const char* value = form && form->current_value
        ? form->current_value
        : (form ? form->value : "");
    uint32_t value_len = form ? form->current_value_len : 0;
    uint32_t offset_u16 = tc_utf8_to_utf16_offset(value ? value : "",
        value_len, hit.offset);

    // the geometry read is shared by Lambda and JS, with IDL UTF-16 offsets.
    RootFrame roots(1);
    Rooted<Item> node(roots, dom_wrap_element(elem));
    static const char* const keys[] = { "node", "offset", "byteOffset" };
    Item values[] = { node.get(), (Item){.item = i2it((int64_t)offset_u16)},
        (Item){.item = i2it((int64_t)hit.offset)} };
    return dom_result_map(elem->doc, keys, values, 3);
}

static DomElement* dom_op_text_control(Item n);

struct TextControlRangeRectContext {
    DomDocument* doc;
    Rooted<Item>* result;
    float origin_x, origin_y, layout_x, layout_y, scale_x, scale_y;
    float scroll_x, scroll_y, right, bottom;
};

static void dom_text_control_range_rect(float x, float y, float width, float height,
                                        void* data) {
    auto* ctx = (TextControlRangeRectContext*)data;
    // selection rectangles are layout-space; project and clip them to the painted control.
    float left = ctx->origin_x + (x - ctx->layout_x - ctx->scroll_x) * ctx->scale_x;
    float top = ctx->origin_y + (y - ctx->layout_y - ctx->scroll_y) * ctx->scale_y;
    float right = left + width * ctx->scale_x;
    float bottom = top + height * ctx->scale_y;
    left = fmaxf(left, ctx->origin_x);
    top = fmaxf(top, ctx->origin_y);
    right = fminf(right, ctx->right);
    bottom = fminf(bottom, ctx->bottom);
    if (right <= left || bottom <= top) return;
    RootFrame roots(1);
    Rooted<Item> rect(roots, dom_make_rect_data(ctx->doc, left, top, right - left, bottom - top));
    js_array_push(ctx->result->get(), rect.get());
}

extern "C" Item dom_core_text_control_range_rects(Item n, Item start, Item end) {
    DomElement* elem = dom_op_text_control(n);
    if (!elem || !_js_current_ui_context || !elem->doc ||
        !dom_ensure_geometry_snapshot(elem->doc)) return ItemNull;
    tc_ensure_init(elem);
    ViewBlock* block = lam::view_require_block(elem);
    FormControlProp* form = elem->form_storage();
    if (!block || !form || block->width <= 0.0f || block->height <= 0.0f) return ItemNull;
    const char* value = form->current_value ? form->current_value : form->value;
    if (!value) value = "";
    int64_t start_u16 = it2i(start);
    int64_t end_u16 = it2i(end);
    uint32_t first = tc_utf16_to_utf8_offset(value, form->current_value_len,
        start_u16 < 0 ? 0 : start_u16 > UINT32_MAX ? UINT32_MAX : (uint32_t)start_u16);
    uint32_t last = tc_utf16_to_utf8_offset(value, form->current_value_len,
        end_u16 < 0 ? 0 : end_u16 > UINT32_MAX ? UINT32_MAX : (uint32_t)end_u16);
    float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
    dom_engine_visual_bounds(static_cast<View*>(elem), &x, &y, &width, &height);
    RootFrame roots(1);
    Rooted<Item> result(roots, js_array_new(0));
    TextControlRangeRectContext ctx = {elem->doc, &result, x, y, block->x, block->y,
        width / block->width, height / block->height, form->scroll_x, form->scroll_y,
        x + width, y + height};
    if (!dom_engine_text_control_selection_rects(_js_current_ui_context,
            elem, first, last, dom_text_control_range_rect, &ctx)) return ItemNull;
    return result.get();
}
JS_FORWARD_ITEM(dom_text_control_caret_bounds_bridge, (void* elem), dom_text_control_caret_bounds, ((DomElement*)elem))
JS_FORWARD_ITEM(dom_text_control_boundary_from_point_bridge, (void* elem,                                                                Item x_arg,                                                                Item y_arg), dom_text_control_boundary_from_point, ((DomElement*)elem, x_arg, y_arg))
JS_FORWARD_ITEM(dom_boundary_from_point_bridge, (void* elem,                                                   Item x_arg,                                                   Item y_arg,                                                   Item behavior_arg), dom_boundary_from_point, ((DomElement*)elem, x_arg, y_arg, behavior_arg))

extern "C" Item dom_get_bounding_client_rect_bridge(void* dom_elem) {
    DomElement* elem = (DomElement*)dom_elem;
    if (!elem) return ItemNull;
    if (dom_geometry_box_is_absent(elem)) {
        return dom_make_rect_object_in(elem->doc, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    // CSSOM View §6 returns the visual border-box after CSS transforms.
    dom_engine_visual_bounds(static_cast<View*>(elem), &x, &y, &width, &height);
    // a collapsed transform has real zero visual dimensions, independent of its layout size.
    return dom_make_rect_object_in(elem->doc, x, y, width, height);
}

extern "C" Item dom_get_client_rects_bridge(void* dom_elem) {
    DomElement* elem = (DomElement*)dom_elem;
    if (dom_geometry_box_is_absent(elem)) {
        return dom_static_rect_list_from_array(js_array_new(0));
    }

    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    dom_engine_visual_bounds(static_cast<View*>(elem), &x, &y, &w, &h);

    // This built the same eight fields by hand, which is why it kept crashing
    // after dom_make_rect learned a realm-free path: one rect, one builder.
    // (The hand-rolled copy also truncated every coordinate to an integer.)
    RootFrame roots(2);
    Rooted<Item> rect_root(roots, dom_make_rect_in(elem->doc, x, y, w, h));
    Rooted<Item> array_root(roots, js_array_new(0));
    js_array_push(array_root.get(), rect_root.get());
    return dom_static_rect_list_from_array(array_root.get());
}

static DomScrollAlign dom_scroll_align_from_item(Item value,
                                                 DomScrollAlign fallback) {
    const char* name = fn_to_cstr(value);
    if (!name) return fallback;
    if (strcmp(name, "start") == 0) return DOM_SCROLL_ALIGN_START;
    if (strcmp(name, "center") == 0) return DOM_SCROLL_ALIGN_CENTER;
    if (strcmp(name, "end") == 0) return DOM_SCROLL_ALIGN_END;
    if (strcmp(name, "nearest") == 0) return DOM_SCROLL_ALIGN_NEAREST;
    return fallback;
}

static Item dom_scroll_into_view_with_options(DomElement* elem,
                                               Item* args, int argc) {
    if (!elem) return make_js_undefined();
    DomScrollAlign block = DOM_SCROLL_ALIGN_START;
    DomScrollAlign inline_align = DOM_SCROLL_ALIGN_NEAREST;
    DomScrollBehavior behavior = DOM_SCROLL_BEHAVIOR_AUTO;
    if (argc >= 1 && get_type_id(args[0]) == LMD_TYPE_MAP) {
        RootFrame roots(1);
        Rooted<Item> options(roots, args[0]);
        block = dom_scroll_align_from_item(
            dom_realm_get_cstr(options.get(), "block"), block);
        inline_align = dom_scroll_align_from_item(
            dom_realm_get_cstr(options.get(), "inline"), inline_align);
        behavior = dom_scroll_behavior_from_item(
            dom_realm_get_cstr(options.get(), "behavior"));
    } else if (argc >= 1 && get_type_id(args[0]) == LMD_TYPE_BOOL &&
               !it2b(args[0])) {
        block = DOM_SCROLL_ALIGN_END;
    }
    dom_queue_scroll_into_view(elem, false, false, block, inline_align, behavior);
    log_debug("dom_scrollIntoView: queued target <%s>",
              elem->tag_name() ? elem->tag_name() : "?");
    return make_js_undefined();
}

extern "C" Item dom_scroll_into_view_bridge(void* dom_elem) {
    return dom_scroll_into_view_with_options((DomElement*)dom_elem, nullptr, 0);
}

static bool dom_hidden_until_found(DomElement* element) {
    const char* hidden = dom_element_attribute_value_ns(element, "", "hidden");
    return hidden && str_ieq_cstr(hidden, "until-found");
}

extern "C" void dom_scroll_to_fragment_target(void* target, bool dispatch_beforematch) {
    DomElement* element = (DomElement*)target;
    if (!element || !dom_node_is_connected(element)) return;
    DomDocument* document = element->doc;
    DomNodeRef target_ref = dom_node_ref(element);
    if (!dom_node_pin(document, target_ref, DOM_NODE_PIN_EVENT_QUEUE)) return;

    // Freeze the flat-tree ancestors before beforematch handlers can move them.
    struct AncestorReveal { DomNodeRef ref; bool details; };
    lam::ArrayList<AncestorReveal> ancestors(MEM_CAT_DOM);
    auto add_ancestor = [&](DomElement* node, bool details) {
        DomNodeRef ref = dom_node_ref(node);
        if (!dom_node_pin(document, ref, DOM_NODE_PIN_EVENT_QUEUE)) return false;
        if (ancestors.push_back({ref, details})) return true;
        dom_node_unpin(document, ref, DOM_NODE_PIN_EVENT_QUEUE);
        return false;
    };
    for (DomElement* node = element; node;) {
        DomElement* parent = dom_flat_tree_parent(node);
        if (!parent) break;
        if (dom_hidden_until_found(node) && !add_ancestor(node, false)) break;
        if (dom_element_is_html_tag(parent, MARKUP_NAME_DETAILS) &&
            !parent->has_attribute("open") && dom_details_first_summary(parent) != node &&
            !add_ancestor(parent, true)) {
            break;
        }
        node = parent;
    }
    for (const AncestorReveal& action : ancestors) {
        DomNode* live = action.ref.address;
        DomElement* ancestor = live ? live->as_element() : nullptr;
        if (!ancestor || ancestor->doc != document || !dom_node_is_connected(ancestor)) break;
        if (action.details) {
            if (ancestor->has_attribute("open")) break;
            if (ancestor->set_attribute("open", ""))
                dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, ancestor, ancestor->parent, "open");
            continue;
        }
        if (!dom_hidden_until_found(ancestor)) break;
        const char* previous = ancestor->get_attribute("hidden");
        if (dispatch_beforematch && dom_realm_active()) {
            RootFrame roots(3);
            Rooted<Item> node(roots, dom_wrap_element(ancestor));
            Rooted<Item> event(roots, js_create_native_event("beforematch", true, false));
            Rooted<Item> name(roots, js_name_item("hidden"));
            if (item_is_error(event.get()) || item_is_error(dom_dispatch_event(node.get(), event.get()))) break;
            if (ancestor->doc != document || !dom_node_is_connected(ancestor) ||
                !dom_hidden_until_found(ancestor)) break;
            dom_core_remove_attribute_ns(node.get(), ItemNull, name.get());
        } else if (dom_element_remove_attribute_ns(ancestor, "", "hidden")) {
            dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, ancestor, ancestor->parent, "hidden", previous);
        }
    }
    if (element->doc == document && dom_node_is_connected(element)) {
        dom_scroll_into_view_bridge(element);
        if (dispatch_beforematch) dom_ensure_geometry_snapshot(document);
    }
    for (const AncestorReveal& action : ancestors)
        dom_node_unpin(document, action.ref, DOM_NODE_PIN_EVENT_QUEUE);
    dom_node_unpin(document, target_ref, DOM_NODE_PIN_EVENT_QUEUE);
}

extern "C" Item dom_scroll_operation_bridge(Item elem_item,
                                                JubeDomElementOperation operation,
                                                Item* args, int argc) {
    float x = 0.0f;
    float y = 0.0f;
    DomScrollBehavior behavior = DOM_SCROLL_BEHAVIOR_AUTO;
    if (argc >= 1 && get_type_id(args[0]) == LMD_TYPE_MAP) {
        Item left = dom_realm_get_cstr(args[0], "left");
        Item top = dom_realm_get_cstr(args[0], "top");
        x = dom_item_to_float(left);
        y = dom_item_to_float(top);
        if (operation != JUBE_DOM_SCROLL_BY) {
            if (is_js_undefined(left)) {
                x = dom_item_to_float(dom_get_property_impl(
                    elem_item, js_string_key("scrollLeft")));
            }
            if (is_js_undefined(top)) {
                y = dom_item_to_float(dom_get_property_impl(
                    elem_item, js_string_key("scrollTop")));
            }
        }
        behavior = dom_scroll_behavior_from_item(
            dom_realm_get_cstr(args[0], "behavior"));
    } else {
        if (argc >= 1) x = dom_item_to_float(args[0]);
        if (argc >= 2) y = dom_item_to_float(args[1]);
    }
    if (x != x) x = 0.0f;
    if (y != y) y = 0.0f;
    if (operation == JUBE_DOM_SCROLL_BY) {
        x += dom_item_to_float(dom_get_property_impl(elem_item, js_string_key("scrollLeft")));
        y += dom_item_to_float(dom_get_property_impl(elem_item, js_string_key("scrollTop")));
    }
    // One scroll API call updates both axes and applies one behavior decision.
    dom_scroll_operation_override = {true, x, y, behavior};
    dom_set_property_impl(elem_item, js_string_key("scrollTop"), dom_float_item(y));
    dom_scroll_operation_override = {};
    return make_js_undefined();
}

static bool dom_append_backed_element(DomElement* parent, DomNode* child,
                                     bool notify_removal = true) {
    if (!parent || !child || !child->is_element()) return false;
    parent = dom_prepare_children_for_mutation(parent);
    if (!parent) return false;
    if (child->parent == (DomNode*)parent && parent->last_child == child) return true;
    if (notify_removal) dom_pre_remove_for_move(parent, child);
    DomElement* child_elem = child->as_element();
    int64_t backed_index = dom_backed_node_index(parent, child_elem);
    if (backed_index >= 0) {
        if (child->parent == parent) {
            // Move an existing sibling through both trees so the backing order
            // stays aligned with the DOM appendChild() ordering rule.
            if (!dom_remove_backed_child(parent, child)) return false;
        } else if (child->parent) {
            if (!child->parent->is_element() ||
                !((DomNode*)child->parent)->remove_child(child)) return false;
        } else if (!dom_remove_backed_element_item(parent, child_elem,
                                                       backed_index)) {
            return false;
        }
        return parent->append_child(child_elem);
    }
    if (child->parent) {
        if (!child->parent->is_element()) return false;
        DomElement* previous_parent = child->parent->as_element();
        if (previous_parent == parent && parent->last_child == child) {
            return true;
        }
        // appendChild() moves an existing node before appending it.  Passing a
        // linked child straight to MarkEditor duplicates its backing entry and
        // leaves the DOM sibling chain inconsistent after library capability
        // probes reappend a temporary fieldset.
        if (!dom_remove_backed_child(previous_parent, child)) return false;
    }
    if (!parent->append_child(child_elem)) return false;
    if (child->parent != parent) {
        // UI-mode MarkEditor updates the backing Element tree but does not own
        // dynamically-created DomNode links; retain both trees for event-time
        // reconciliation and selector traversal.
        return ((DomNode*)parent)->append_child(child);
    }
    return true;
}

static const RadiantDomBackedTreeOps lambda_backed_tree_operations = {
    dom_prepare_children_for_mutation, dom_remove_backed_child,
};

static bool dom_insert_backed_element(DomElement* parent, DomNode* child, DomNode* reference) {
    return radiant_dom_insert_backed_element(parent, child, reference, &lambda_backed_tree_operations);
}

static bool dom_insert_backed_text(DomElement* parent, DomText* text, DomNode* reference) {
    return radiant_dom_insert_backed_text(parent, text, reference, &lambda_backed_tree_operations);
}

static bool dom_append_backed_child(DomElement* parent, DomNode* child,
                                   bool notify_removal = true) {
    if (child->is_element()) return dom_append_backed_element(parent, child, notify_removal);
    if (child->is_text()) {
        if (notify_removal) dom_pre_remove_if_attached(child);
        return dom_insert_backed_text(parent, child->as_text(), nullptr);
    }
    return dom_detach_dom_node(child, notify_removal) && ((DomNode*)parent)->append_child(child);
}

extern "C" bool dom_parser_move_child(void* parent_ptr, void* child_ptr) {
    DomElement* parent = (DomElement*)parent_ptr;
    DomNode* child = (DomNode*)child_ptr;
    if (!parent || !child || dom_node_ancestor_document(child) != parent->doc) {
        log_error("dom_parser_move: invalid document for parent=%p child=%p", parent, child);
        return false;
    }
    // parser staging preserves backing order without publishing script mutations or reactions.
    bool appended = dom_append_backed_child(parent, child, false);
    if (!appended) log_error("dom_parser_move: could not append node type=%d to %s", child->node_type, parent->tag_name());
    return appended;
}

static bool dom_insert_fragment_children_before(DomElement* parent,
                                                DomElement* fragment,
                                                DomNode* ref_child,
                                                bool notify_observers = true) {
    if (!parent || !fragment ||
        (ref_child && ref_child->parent != (DomNode*)parent)) return false;
    RootFrame roots(4);
    Rooted<Item> owner(roots, dom_wrap_element(parent)), source(roots, dom_wrap_element(fragment));
    Rooted<Item> reference(roots, ref_child ? dom_wrap_element(ref_child) : ItemNull);
    Rooted<Item> added(roots, ItemNull);
    if (notify_observers) {
        // snapshot actual children before backing edits empty the fragment (D6.3.3).
        added.set(dom_observers_node_snapshot(fragment->first_child, true));
        if (item_is_error(added.get())) return false;
    }
    // backing edits can relink surviving wrappers; never follow the old sibling chain.
    while (DomNode* child = fragment->first_child) {
        if (!dom_prepare_cross_document_insertion(child, parent)) {
            return false;
        }
        if (child->is_element()) {
            // Appending retains its backing-aware move path: inserting at the
            // computed end index bypasses its existing sibling-order repair.
            bool inserted = ref_child
                ? dom_insert_backed_element(parent, child, ref_child)
                : dom_append_backed_element(parent, child);
            if (!inserted) return false;
        } else if (child->is_text()) {
            dom_pre_remove_if_attached(child);
            if (!dom_insert_backed_text(parent, child->as_text(), ref_child)) {
                return false;
            }
        } else if (!dom_detach_dom_node(child) ||
                   !((DomNode*)parent)->insert_before(child, ref_child)) {
            return false;
        }
        dom_post_insert((DomNode*)parent, child);
    }
    if (notify_observers) {
        dom_observers_children_replace_notify(parent, added.get(), ItemNull);
        dom_mutation_notify();
    }
    return true;
}

static bool dom_append_fragment_children(DomElement* parent,
                                         DomElement* fragment) {
    // DOM Standard pre-insertion splices fragment children; append is the
    // no-reference specialization shared by appendChild() and append().
    return dom_insert_fragment_children_before(parent, fragment, nullptr);
}

static void dom_tree_post_insert(DomNode* parent, DomNode* child) {
    dom_post_insert(parent, child);
}

static void dom_tree_notify_insert(DomNode* parent, DomNode* child) {
    dom_mutation_notify(DOM_JS_MUTATION_CHILD_INSERT, child, parent);
}

static bool dom_insert_before_child(DomElement* parent, DomNode* child, DomNode* ref_child) {
    static const RadiantDomTreeMutationOps operations = {
        {dom_prepare_children_for_mutation, dom_remove_backed_child},
        dom_pre_remove_for_move, dom_tree_post_insert, dom_tree_notify_insert,
    };
    return radiant_dom_insert_before_child(parent, child, ref_child, &operations);
}

static bool dom_insert_text_before_child(DomElement* parent, Item text_item,
                                            DomNode* ref_child) {
    if (!parent || get_type_id(text_item) != LMD_TYPE_STRING) return false;
    String* source = it2s(text_item);
    if (!source) return false;

    if (parent->is_synthetic()) {
        DomText* text = DomText::create_detached_copy(
            parent->doc, source->chars, source->len);
        if (!text || !((DomNode*)parent)->insert_before(text, ref_child)) return false;
        dom_post_insert((DomNode*)parent, text);
        dom_mutation_notify(DOM_JS_MUTATION_CHILD_INSERT, text,
                               (DomNode*)parent);
        return true;
    }
    if (!parent->doc || !parent->doc->input) return false;

    int64_t insert_index = dom_backed_insertion_index(parent, ref_child);
    if (insert_index < 0) return false;
    MarkEditor editor(parent->doc, EDIT_MODE_INLINE);
    Element* parent_backing = dom_element_to_element(parent);
    Item result = editor.dom_insert_child({.element = parent_backing},
                                            (int)insert_index, text_item);
    if (get_type_id(result) != LMD_TYPE_ELEMENT ||
        result.element != parent_backing ||
        insert_index >= parent_backing->length) {
        log_error("dom_insert_text_before_child: inline insert changed backing identity");
        return false;
    }

    String* inserted_string = parent_backing->items[insert_index].get_string();
    DomText* inserted_text = nullptr;
    if (parent->doc->input->ui_mode) {
        for (DomNode* candidate = parent->first_child; candidate;
             candidate = candidate->next_sibling) {
            if (candidate->is_text() &&
                candidate->as_text()->native_string == inserted_string) {
                inserted_text = candidate->as_text();
                break;
            }
        }
    } else {
        inserted_text = DomText::create(inserted_string, parent);
        if (inserted_text &&
            !((DomNode*)parent)->insert_before(inserted_text, ref_child)) {
            inserted_text = nullptr;
        }
    }
    if (!inserted_text) return false;
    dom_post_insert((DomNode*)parent, inserted_text);
    dom_mutation_notify(DOM_JS_MUTATION_CHILD_INSERT, inserted_text,
                           (DomNode*)parent);
    return true;
}


extern "C" bool dom_remove_backed_child(DomElement* parent, DomNode* child) {
    if (!parent || !child) return false;
    parent = dom_prepare_children_for_mutation(parent, child);
    return dom_remove_and_update_slots(parent, child, dom_remove_prepared_backed_child);
}

static bool dom_replace_document_element(DomElement* old_root,
                                            DomElement* replacement) {
    if (!old_root || !replacement || old_root == replacement ||
        !old_root->doc || old_root->doc->root != old_root ||
        replacement->is_synthetic()) {
        return old_root == replacement;
    }

    DomDocument* doc = old_root->doc;
    if (!doc->input || replacement->parent) return false;

    // Use the document proxy as the logical parent for adoption and DOM links;
    // the parser's #document Mark element remains the persistent backing root.
    DomElement* document_node = (DomElement*)dom_get_or_create_doc_node(doc);
    if (!document_node || !dom_prepare_cross_document_insertion(
            (DomNode*)replacement, document_node)) {
        return false;
    }

    Element* replacement_backing = dom_element_to_element(replacement);
    Element* old_backing = dom_element_to_element(old_root);
    // D5.5.3: the parser's document list can still name the source of a copied root.
    Element* old_source = dom_element_render_source(old_root);
    if (!replacement_backing || !old_backing) return false;

    Element* input_root = doc->input->root.element;
    if (!input_root) return false;

    int64_t old_index = -1;
    bool input_is_document = false;
    TypeElmt* input_root_type = (TypeElmt*)input_root->type;
    if (input_root_type && input_root_type->name.str &&
        strcmp(input_root_type->name.str, "#document") == 0) {
        input_is_document = true;
        for (int64_t i = 0; i < input_root->length; i++) {
            Item child = input_root->items[i];
            if (get_type_id(child) == LMD_TYPE_ELEMENT &&
                (child.element == old_backing || child.element == old_source)) {
                old_index = i;
                break;
            }
        }
    } else if (input_root == old_backing || input_root == old_source) {
        old_index = 0;
    }
    if (old_index < 0) return false;

    dom_pre_remove((DomNode*)old_root, false);
    if (input_is_document) {
        MarkEditor editor(doc, EDIT_MODE_INLINE);
        Item result = editor.dom_replace_child(
            {.element = input_root}, (int)old_index,
            {.element = replacement_backing});
        if (get_type_id(result) != LMD_TYPE_ELEMENT ||
            result.element != input_root) {
            log_error("dom_replace_document_element: backing root changed identity");
            return false;
        }
    } else {
        doc->input->root = {.element = replacement_backing};
    }

    DomNode* old_parent = old_root->parent;
    DomNode* old_next = old_root->next_sibling;
    DomNode* link_prev = nullptr;
    if (old_parent && old_parent->is_element()) {
        DomElement* parent = old_parent->as_element();
        for (DomNode* current = parent->first_child; current;
             current = current->next_sibling) {
            if (current == old_root) break;
            link_prev = current;
        }
        if (link_prev) {
            link_prev->next_sibling = lam::own((DomNode*)replacement);
        } else {
            parent->first_child = lam::own((DomNode*)replacement);
        }
        if (old_next) {
            old_next->prev_sibling = lam::up((DomNode*)replacement);
        } else {
            parent->last_child = lam::up((DomNode*)replacement);
        }
    }
    dom_node_cancel_detached(doc, (DomNode*)replacement);
    replacement->parent = lam::up(old_parent);
    // Document proxies intentionally keep the documentElement's prev link
    // null even when a synthetic doctype precedes it.
    replacement->prev_sibling = old_root->prev_sibling;
    replacement->next_sibling = lam::own(old_next);
    old_root->parent = nullptr;
    old_root->prev_sibling = nullptr;
    old_root->next_sibling = nullptr;

    doc->root = lam::up(replacement);
    doc->html_root = lam::up(replacement_backing);
    dom_node_schedule_detached(doc, (DomNode*)old_root);
    dom_mutation_notify(DOM_JS_MUTATION_TREE_REPLACE,
                           (DomNode*)replacement, old_parent);
    return true;
}

static bool dom_is_document_element_child(DomNode* node) {
    if (!node || !node->is_element()) return false;
    DomElement* element = node->as_element();
    const char* tag = element->tag_name();
    // Processing instructions retain their target as tag_name but the Mark
    // backing uses '?' to distinguish them from document elements.
    const Element* backing = dom_element_to_element(element);
    const TypeElmt* backing_type = backing ? (const TypeElmt*)backing->type : nullptr;
    if (backing_type && backing_type->name.str &&
            backing_type->name.str[0] == '?') return false;
    return tag && tag[0] != '?' && tag[0] != '!' &&
        strcmp(tag, "#document-fragment") != 0 && strcmp(tag, "#document") != 0;
}

static void dom_document_refresh_root(DomElement* parent) {
    if (!parent || !parent->doc || parent->doc->js.doc_node != parent) return;
    parent->doc->root = nullptr;
    for (DomNode* node = parent->first_child; node; node = node->next_sibling) {
        if (dom_is_document_element_child(node)) {
            parent->doc->root = lam::up(node->as_element());
            return;
        }
    }
}

static bool dom_document_can_append(DomElement* parent, DomNode* child) {
    if (child && child->as_attribute()) return false;
    if (!parent || !parent->doc || parent->doc->js.doc_node != parent) return true;
    DomNode* current_element = nullptr;
    DomNode* current_doctype = nullptr;
    for (DomNode* node = parent->first_child; node; node = node->next_sibling) {
        if (dom_is_document_element_child(node)) current_element = node;
        if (node->node_type == DOM_NODE_DOCTYPE) current_doctype = node;
    }

    if (child->is_text() || child->node_type == DOM_NODE_DOCUMENT) return false;
    if (child->is_element() && child->as_element()->tag_name() &&
            strcmp(child->as_element()->tag_name(), "#document-fragment") == 0) {
        int element_count = 0;
        for (DomNode* node = child->as_element()->first_child; node;
             node = node->next_sibling) {
            if (node->is_text() || node->node_type == DOM_NODE_DOCTYPE) return false;
            if (dom_is_document_element_child(node)) element_count++;
        }
        return element_count <= 1 && (!element_count || !current_element);
    }
    if (dom_is_document_element_child(child)) {
        return !current_element || current_element == child;
    }
    if (child->node_type == DOM_NODE_DOCTYPE) {
        return (!current_doctype || current_doctype == child) && !current_element;
    }
    return true;
}

extern "C" Item dom_append_child_bridge(void* parent_ptr, Item child_arg) {
    DomElement* elem = (DomElement*)parent_ptr;
    if (!elem) return ItemNull;
    DomNode* child_node = (DomNode*)dom_unwrap_element(child_arg);
    if (!child_node) {
        log_error("dom_append_child_bridge: argument is not a DOM node");
        return ItemNull;
    }
    if (dom_host_including_contains(child_node, elem)) {
        // reject an ancestor before either tree can acquire a parent cycle.
        return dom_insertion_ancestor_error();
    }
    if (!dom_document_can_append(elem, child_node)) {
        return dom_raise_named("HierarchyRequestError",
            "Document cannot have this child");
    }
    DomScriptReactionScope script_reactions(elem->doc);
    if (child_node->is_element()) {
        DomElement* child_elem = child_node->as_element();
        if (child_elem->tag_name() && strcmp(child_elem->tag_name(), "#document-fragment") == 0) {
            if (!dom_append_fragment_children(elem, child_elem)) return ItemNull;
            dom_document_refresh_root(elem);
            return child_arg;
        }
    }
    if (!dom_prepare_cross_document_insertion(child_node, elem)) return ItemNull;
    if (!dom_append_backed_child(elem, child_node)) return ItemNull;
    dom_post_insert((DomNode*)elem, child_node);
    dom_document_refresh_root(elem);
    if (child_node->is_element() && child_node->as_element()->tag() == MARKUP_NAME_OPTION &&
        elem->tag() == MARKUP_NAME_SELECT) {
        _select_ask_for_reset(elem);
    }
    log_debug("dom-edit tree trace: append parent=%s first=%s",
              elem->tag_name() ? elem->tag_name() : "?",
              elem->first_child && elem->first_child->is_element()
                  ? elem->first_child->as_element()->tag_name()
                  : elem->first_child && elem->first_child->is_text() ? "#text" : "null");
    dom_mutation_notify(DOM_JS_MUTATION_CHILD_INSERT, child_node, (DomNode*)elem);
    if (child_node->is_element()) {
        DomElement* ce = child_node->as_element();
        if (ce->tag_name() && strcmp(ce->tag_name(), "iframe") == 0) {
            _schedule_iframe_load(ce);
        }
    }
    return child_arg;
}

extern "C" Item dom_remove_child_bridge(void* parent_ptr, Item child_arg) {
    DomElement* elem = (DomElement*)parent_ptr;
    if (!elem) return ItemNull;
    DomNode* child_node = (DomNode*)dom_unwrap_element(child_arg);
    if (!child_node) {
        log_error("dom_remove_child_bridge: argument is not a DOM node");
        return ItemNull;
    }
    dom_pre_remove(child_node);
    if (!dom_remove_backed_child(elem, child_node)) return ItemNull;
    dom_document_refresh_root(elem);
    if (child_node->is_element() && child_node->as_element()->tag() == MARKUP_NAME_OPTION &&
        elem->tag() == MARKUP_NAME_SELECT) {
        _select_ask_for_reset(elem);
    }
    dom_mutation_notify(DOM_JS_MUTATION_CHILD_REMOVE, child_node, (DomNode*)elem);
    return child_arg;
}

extern "C" Item dom_insert_before_bridge(void* parent_ptr, Item new_child_arg,
                                            Item ref_child_arg) {
    DomElement* elem = (DomElement*)parent_ptr;
    if (!elem) return ItemNull;
    DomNode* new_child = (DomNode*)dom_unwrap_element(new_child_arg);
    DomNode* ref_child = (DomNode*)dom_unwrap_element(ref_child_arg);
    if (!new_child) return ItemNull;
    DomNode* parent_node = (DomNode*)elem;
    if (new_child == ref_child) {
        // insertBefore(node, node) must stay a no-op; detaching first drops
        // keyed reconciler children and changes live-range behavior.
        return new_child_arg;
    }
    if (dom_host_including_contains(new_child, parent_node)) {
        return dom_insertion_ancestor_error();
    }
    if (ref_child && ref_child->parent != parent_node) {
        log_error("dom_insert_before_bridge: reference node is not a child of target parent");
        return ItemNull;
    }
    DomScriptReactionScope script_reactions(elem->doc);
    if (new_child->is_element()) {
        DomElement* new_elem = new_child->as_element();
        if (new_elem->tag_name() && strcmp(new_elem->tag_name(), "#document-fragment") == 0) {
            if (!dom_insert_fragment_children_before(elem, new_elem, ref_child)) {
                return ItemNull;
            }
            return new_child_arg;
        }
    }
    if (!dom_prepare_cross_document_insertion(new_child, elem)) return ItemNull;
    if (!dom_insert_before_child(elem, new_child, ref_child)) {
        return ItemNull;
    }
    log_debug("dom-edit tree trace: insert parent=%s first=%s",
              elem->tag_name() ? elem->tag_name() : "?",
              elem->first_child && elem->first_child->is_element()
                  ? elem->first_child->as_element()->tag_name()
                  : elem->first_child && elem->first_child->is_text() ? "#text" : "null");
    return new_child_arg;
}

static Item dom_table_row_insert_cell(Item index_arg) {
    DomNode* receiver = (DomNode*)dom_unwrap_element(dom_realm_receiver());
    if (!receiver || !receiver->is_element() ||
            !_is_tag(receiver->as_element(), "tr")) {
        return dom_raise_type_error("insertCell requires a table row");
    }
    DomElement* row = receiver->as_element();
    int64_t index = get_type_id(index_arg) == LMD_TYPE_UNDEFINED
        ? -1 : dom_to_integer_or_zero(index_arg);
    int64_t count = 0;
    DomNode* reference = nullptr;
    for (DomNode* child = dom_first_script_visible_child(row); child;
         child = dom_next_script_visible_sibling(child)) {
        if (!child->is_element() ||
                (!_is_tag(child->as_element(), "td") &&
                 !_is_tag(child->as_element(), "th"))) continue;
        if (count == index) reference = child;
        count++;
    }
    if (index < -1 || index > count) {
        return dom_throw_index_size_error("insertCell index is out of range");
    }
    RootFrame roots(4);
    Rooted<Item> document(roots, dom_owner_document_from_node(receiver));
    Rooted<Item> tag(roots, js_name_item("td"));
    Rooted<Item> cell(roots, dom_fp_create_element(document.get(), tag.get()));
    if (get_type_id(cell.get()) == LMD_TYPE_NULL) return ItemNull;
    Rooted<Item> before(roots, reference ? dom_wrap_element(reference) : ItemNull);
    return dom_insert_before_bridge(row, cell.get(), before.get());
}

extern "C" Item dom_remove_bridge(void* node_ptr) {
    DomNode* node = (DomNode*)node_ptr;
    if (!node) return ItemNull;
    if (node->parent) {
        DomNode* old_parent = node->parent;
        DomElement* owner_select = nullptr;
        if (node->is_element() && node->as_element()->tag() == MARKUP_NAME_OPTION) {
            owner_select = dom_select_option_owner(node->as_element());
        }
        // removal must notify live ranges before native sibling links change.
        dom_pre_remove(node);
        if (old_parent->is_element()) {
            // Node.remove() must share removeChild()'s dual-tree path. Leaving
            // the Mark entry behind after an SVG library tears down its Paper
            // makes a later textContent clear operate on a retired wrapper.
            if (!dom_remove_backed_child(old_parent->as_element(), node)) {
                return ItemNull;
            }
        } else if (!old_parent->remove_child(node)) {
            return ItemNull;
        }
        if (owner_select) _select_ask_for_reset(owner_select);
        dom_mutation_notify(DOM_JS_MUTATION_CHILD_REMOVE, node, old_parent);
    }
    return ItemNull;
}

extern "C" Item dom_adopt_node_bridge(Item node_arg) {
    DomNode* node = (DomNode*)dom_unwrap_element(node_arg);
    if (!node) return ItemNull;
    if (DomElement* element = node->as_element(); element && element->template_content_host() &&
            element->doc != _js_current_document) {
        return dom_raise_named("NotSupportedError", "Template contents use their host's native document.");
    }
    if (DomAttr* attribute = node->as_attribute()) {
        if (attribute->owner_element) dom_core_remove_attribute_node(
            dom_wrap_element(attribute->owner_element), node_arg);
        DomElement* document_node = (DomElement*)dom_get_or_create_doc_node(_js_current_document);
        return dom_prepare_cross_document_insertion(node, document_node) ? node_arg : ItemError;
    }
    // adoptNode detaches through remove() bookkeeping so live ranges/focus see the original parent.
    dom_remove_bridge((void*)node);
    // adoption must transfer detached node ownership, just as cross-document insertion does.
    DomElement* document_node = (DomElement*)dom_get_or_create_doc_node(_js_current_document);
    if (!dom_prepare_cross_document_insertion(node, document_node)) return ItemError;
    dom_clear_detached_template_owner(node);
    return node_arg;
}

extern "C" Item dom_location_navigate_bridge(void* doc_ptr, Item next_url_item,
                                                 bool replace) {
    DomDocument* doc = (DomDocument*)doc_ptr;
    const char* next_url = fn_to_cstr(next_url_item);
    if (doc && next_url && next_url[0]) {
        if (doc->pending_navigation_url) {
            mem_free(doc->pending_navigation_url);
        }
        doc->pending_navigation_url = mem_strdup(next_url, MEM_CAT_DOM);
        log_info("js-location-navigate: %s navigation to %s",
            replace ? "replace" : "assign", next_url);
    }
    return make_js_undefined();
}

extern "C" Item dom_document_open_bridge(void* doc_ptr) {
    DomDocument* doc = (DomDocument*)doc_ptr;
    if (!doc) return js_get_document_object_value();
    // opening a fresh stream retires the previous document.write insertion point.
    doc->js.write_cursor = nullptr;
    // document.open() reuses the Document and its Selection. Tree mutation
    // below retargets live Range boundaries as children are removed.
    DomElement* body = dom_document_body_element(doc);
    if (body) {
        // clearing only native links lets the next Mark-aware write resurrect the old body.
        dom_replace_inner_html(body, strview_init("", 0), true);
    }
    // chaining open().write() must retain the receiving document, including iframe documents.
    return doc_to_proxy_item(doc);
}

extern "C" Item dom_document_write_bridge(void* doc_ptr, Item text_arg) {
    DomDocument* doc = (DomDocument*)doc_ptr;
    if (!doc || !doc->root) return ItemNull;
    // written scripts reenter the realm and may collect the caller's dynamic markup string.
    RootFrame roots(1);
    Rooted<Item> markup(roots, text_arg);
    const char* text = fn_to_cstr(markup.get());
    if (!text) return ItemNull;

    size_t length = markup.get().get_len();
    if (!dom_append_document_text(doc, strview_init(text, length))) {
        log_debug("js_document_write_bridge: no body element found");
        return ItemNull;
    }
    log_debug("js_document_write_bridge: parsed %zu bytes at the document insertion point", length);
    return ItemNull;
}

extern "C" Item dom_normalize_bridge(void* elem_ptr) {
    DomElement* elem = (DomElement*)elem_ptr;
    if (!elem) return ItemNull;
    DomNode* child = elem->first_child;
    while (child) {
        if (child->is_text()) {
            DomText* text = child->as_text();
            while (child->next_sibling && child->next_sibling->is_text()) {
                DomText* next_text = child->next_sibling->as_text();
                uint32_t head_u16  = dom_text_utf16_length(text);
                uint32_t tail_u16  = dom_text_utf16_length(next_text);
                size_t new_len = text->length + next_text->length;
                char* combined = pool_join2(elem->doc->document_pool, text->text, text->length,
                                            next_text->text, next_text->length);
                if (!combined) break;
                String* s = dom_document_create_string(elem->doc, combined, new_len);
                pool_free(elem->doc->document_pool, combined);
                if (!s) break;
                // normalize() must replace the surviving Mark string before
                // removing its sibling; otherwise a later innerHTML rebuild
                // relinks both stale text entries into the DOM child list.
                if (!dom_text_replace_backed_string(text, s) &&
                    !dom_text_adopt_document_string(text, elem->doc, s)) break;
                DocState* st = dom_current_state();
                if (st) {
                    dom_mutation_text_replace_data(st, text, head_u16, 0, tail_u16);
                    dom_mutation_text_merge(st, text, next_text, head_u16);
                }
                DomNode* remove_node = child->next_sibling;
                dom_pre_remove(remove_node);
                if (!dom_remove_backed_child(elem, remove_node)) break;
            }
        }
        child = child->next_sibling;
    }
    return ItemNull;
}

static void dom_clone_content_attributes(DomElement* source, DomElement* clone) {
    if (!source || !clone || source->is_synthetic()) return;

    dom_element_set_namespace_identity(clone, dom_element_namespace_uri(source), source->local_name());
    DomAttributeIterator iterator = dom_element_attribute_iterator(source);
    DomAttributeView attribute;
    while (dom_element_next_attribute(&iterator, &attribute)) {
        if (dom_is_internal_attr(attribute.qualified_name)) continue;
        dom_element_set_attribute_ns(clone, attribute.namespace_uri, attribute.qualified_name,
            {attribute.value, attribute.value_length});
    }
}

static DomNode* dom_clone_node_into_document(DomNode* node,
                                              DomDocument* destination,
                                              bool deep,
                                              bool (*include_child)(DomNode*) = nullptr) {
    if (!node || !destination) return nullptr;
    if (DomText* text = node->as_text()) {
        return DomText::create_detached_copy(destination, text->text, text->length);
    }
    if (DomComment* comment = node->as_comment()) {
        // template comment anchors are real children and need destination-owned backing.
        MarkBuilder builder(destination->input);
        Item backing = builder.deep_copy({.element = comment->native_element.get()});
        return backing.element ? dom_comment_create_detached(backing.element, destination) : nullptr;
    }
    DomElement* elem = node->as_element();
    if (!elem) return nullptr;
    // clones need a fresh native element; sharing the source buffer makes later
    // attribute removal on the clone dangle the original's native attribute data.
    MarkBuilder _clone_builder(destination->input);
    Item _clean_elem = _clone_builder.element(elem->tag_name()).final();
    DomElement* clone = dom_element_create(destination, elem->tag_name(), _clean_elem.element);
    if (!clone) return nullptr;
    dom_clone_content_attributes(elem, clone);
    if (elem->has_input_checkedness()) {
        clone->set_input_checkedness(elem->input_checkedness());
        clone->set_checked_dirty(elem->checked_dirty());
    }
    // Script clones keep the preparation result and have no parser owner.
    if (elem->rare_ext && elem->rare_ext->script_already_started) {
        if (DomStyleRareExt* state = clone->ensure_rare_ext()) state->script_already_started = true;
    }
    // CSSOM cloning preserves the declaration block, including names changed by serialization.
    if (CssRule* authored = dom_element_inline_declaration_block(elem))
        dom_element_commit_inline_declarations(clone, authored, elem->get_attribute("style"));
    // DOM cloning must not copy source-bound wrapper caches; their host_data would
    // make clone.classList/style writes mutate the original element.
    clone->tag_id = elem->tag_id;
    auto clone_children = [&](DomElement* source, DomElement* target) {
        for (DomNode* child = source->first_child; child; child = child->next_sibling) {
            if (include_child && !include_child(child)) continue;
            DomNode* cloned_child = dom_clone_node_into_document(child, destination, true, include_child);
            // keep comment, text and element order through the shared backed insertion path.
            if (!cloned_child || !dom_append_backed_child(target, cloned_child, false)) return false;
        }
        return true;
    };
    if (deep) {
        if (DomElement* source = elem->template_contents()) {
            DomElement* target = dom_attach_template_contents(clone);
            if (!target || !clone_children(source, target)) return nullptr;
        }
        if (!clone_children(elem, clone)) return nullptr;
    }
    DomElement* shadow = elem->shadow_root_element();
    const ShadowStyle* state = shadow ? shadow->shadow_style() : nullptr;
    if (state && state->clonable) {
        DomElement* shadow_copy = dom_attach_shadow_root(clone, {
            state->closed, state->delegates_focus, state->manual_slot_assignment,
            true, state->serializable, state->declarative,
        });
        if (!shadow_copy || !clone_children(shadow, shadow_copy)) return nullptr;
    }
    return clone;
}

static bool dom_is_selected_content(DomElement* element) {
    return element && !strcmp(element->local_name(), "selectedcontent") &&
        !strcmp(dom_element_namespace_uri(element), "http://www.w3.org/1999/xhtml");
}

static bool dom_selected_content_include_child(DomNode* node) {
    if (dom_is_generated_pseudo_node(node)) return false;
    DomElement* element = node->as_element();
    if (!element) return true;
    NameId tag = element->tag();
    switch (tag) {
        case MARKUP_NAME_SCRIPT:
            return !dom_element_is_html_tag(element, tag) && !dom_element_is_svg(element);
        case MARKUP_NAME_FRAME: case MARKUP_NAME_IFRAME:
        case MARKUP_NAME_EMBED: case MARKUP_NAME_OBJECT:
            return !dom_element_is_html_tag(element, tag);
        default:
            return true;
    }
}

extern "C" Item dom_clone_node_bridge(void* elem_ptr, Item deep_arg, bool has_deep) {
    DomNode* node = (DomNode*)elem_ptr;
    DomNode* clone = node ? dom_clone_node_into_document(node, dom_node_ancestor_document(node),
        has_deep && js_is_truthy(deep_arg)) : nullptr;
    if (!clone) return ItemNull;
    if (dom_has_inert_template_owner(node)) {
        if (DomElement* element = clone->as_element()) dom_mark_detached_template_owner(element);
        return dom_wrap_element(clone);
    }
    return dom_realm_custom_element_upgrade(dom_wrap_element(clone));
}

extern "C" Item dom_import_node_bridge(void* doc_ptr, void* elem_ptr, bool deep) {
    DomDocument* destination = (DomDocument*)doc_ptr;
    DomNode* source = (DomNode*)elem_ptr;
    // Import creates destination-owned backing storage; adoption of a source
    // clone would leave its Mark attributes tied to the foreign document pool.
    DomNode* clone = dom_clone_node_into_document(source, destination, deep);
    // imported fragment descendants must be initialized before callers bind properties.
    return clone ? dom_custom_element_visit_tree(clone, DOM_CUSTOM_UPGRADE) : ItemNull;
}

extern "C" Item dom_clone_document_bridge(Item document_item, Item deep_arg) {
    DomDocument* source = (DomDocument*)dom_document_from_item(document_item);
    if (!source || !source->input) return ItemNull;
    DomDocument* clone = dom_document_create(source->input);
    if (!clone) return ItemNull;
    // The clone owns its DOM nodes but borrows the parser Input that backs them.
    dom_document_borrow_input_resources(clone);
    clone->xml_document = source->xml_document;
    bool deep = js_is_truthy(deep_arg);
    // A shallow Document clone has no children, including the implicit doctype.
    clone->js.implicit_doctype = deep && source->js.implicit_doctype;
    if (deep && source->root) {
        DomNode* root = dom_clone_node_into_document(source->root, clone, true);
        clone->root = lam::up(root ? root->as_element() : nullptr);
        if (!clone->root) {
            free_document(clone);
            return ItemNull;
        }
    }
    return wrap_foreign_doc(clone);
}

extern "C" Item dom_replace_child_bridge(void* parent_ptr, Item new_child_arg,
                                            Item old_child_arg) {
    DomElement* elem = (DomElement*)parent_ptr;
    if (!elem) return ItemNull;
    DomNode* new_child = (DomNode*)dom_unwrap_element(new_child_arg);
    DomNode* old_child = (DomNode*)dom_unwrap_element(old_child_arg);
    if (!new_child || !old_child) return ItemNull;
    if (old_child->parent != (DomNode*)elem) return ItemNull;
    if (new_child == old_child) {
        // self-replace is tree-stable, but live ranges still observe the remove step.
        dom_pre_remove(old_child);
        return old_child_arg;
    }
    if (dom_host_including_contains(new_child, elem)) {
        return dom_insertion_ancestor_error();
    }
    DomScriptReactionScope script_reactions(elem->doc);
    if (new_child->is_element() &&
        dom_is_document_fragment_element(new_child->as_element())) {
        DomElement* fragment = new_child->as_element();
        DomNode* next = old_child->next_sibling;
        RootFrame roots(4);
        Rooted<Item> previous_root(roots, dom_node_link_item(old_child->prev_sibling));
        Rooted<Item> next_root(roots, dom_node_link_item(next));
        Rooted<Item> added(roots, dom_observers_node_snapshot(fragment->first_child, true));
        Rooted<Item> removed(roots, dom_observers_node_snapshot(old_child, false));
        JS_RETURN_IF_ERROR(added.get());
        JS_RETURN_IF_ERROR(removed.get());
        // remove first so live ranges in the replaced subtree collapse at its
        // old index. Publish the replacement as one childList record.
        dom_pre_remove(old_child);
        if (!dom_remove_backed_child(elem, old_child)) return ItemNull;
        if (!dom_insert_fragment_children_before(elem, fragment, next, false)) return ItemNull;
        dom_observers_children_replace_notify(elem, added.get(), removed.get(), previous_root.get(), next_root.get());
        dom_mutation_notify();
        return old_child_arg;
    }
    if (!dom_prepare_cross_document_insertion(new_child, elem)) return ItemNull;
    if (new_child->parent == (DomNode*)elem) {
        // remove a moved sibling from both trees before replacement rewires its
        // links; otherwise the old position can form a sibling cycle.
        dom_pre_remove(new_child);
        if (!dom_remove_backed_child(elem, new_child)) return ItemNull;
    }

    // Replacing a backed CharacterData node with a backed Element must update
    // the Lambda child list too; the generic DOM-only fallback leaves the
    // source tree stale and the next reconciliation walks a different shape.
    if (new_child->is_element() && old_child->is_text() && elem->doc &&
        elem->doc->input) {
        DomElement* new_elem = new_child->as_element();
        int64_t old_index = dom_backed_node_index(elem, old_child);
        if (new_elem && !new_elem->is_synthetic() && old_index >= 0) {
            if (new_child->parent && new_child->parent != (DomNode*)elem) {
                dom_pre_remove(new_child);
                if (!new_child->parent->is_element() ||
                    !dom_remove_backed_child(new_child->parent->as_element(), new_child)) {
                    return ItemNull;
                }
            }
            dom_pre_remove(old_child);
            if (!dom_node_replace_in_parent(elem, old_child, new_child)) return ItemNull;
            MarkEditor editor(elem->doc, EDIT_MODE_INLINE);
            Item result = editor.dom_replace_child(
                {.element = dom_element_to_element(elem)}, (int)old_index,
                {.element = dom_element_to_element(new_elem)});
            if (get_type_id(result) != LMD_TYPE_ELEMENT ||
                result.element != dom_element_to_element(elem)) {
                log_error("dom_replace_child: text-element replace changed backing identity");
                return ItemNull;
            }
            dom_post_insert((DomNode*)elem, new_child);
            dom_observers_child_replace_notify((DomNode*)elem, new_child, old_child);
            dom_mutation_notify();
            return old_child_arg;
        }
    }

    // The highlight renderer also unwraps a backed Element back into its text
    // child. Move that text out of its old backing parent before replacing the
    // element, otherwise the old span remains in the Lambda child list and a
    // later relink traverses a different tree from the live DOM.
    if (new_child->is_text() && old_child->is_element() && elem->doc &&
        elem->doc->input) {
        DomText* new_text = new_child->as_text();
        DomElement* old_elem = old_child->as_element();
        String* replacement_string = new_text ? new_text->native_string : nullptr;
        int64_t old_index = dom_backed_node_index(elem, old_elem);
        if (new_text && replacement_string && old_elem && old_index >= 0) {
            if (new_child->parent && new_child->parent != (DomNode*)elem) {
                dom_pre_remove(new_child);
                if (!new_child->parent->is_element() ||
                    !dom_remove_backed_child(new_child->parent->as_element(), new_child)) {
                    return ItemNull;
                }
            }
            if (!new_text->native_string) new_text->native_string = lam::up(replacement_string);
            dom_pre_remove(old_child);
            if (!dom_node_replace_in_parent(elem, old_child, new_child)) return ItemNull;
            MarkEditor editor(elem->doc, EDIT_MODE_INLINE);
            Item result = editor.dom_replace_child(
                {.element = dom_element_to_element(elem)}, (int)old_index,
                {.item = s2it(replacement_string)});
            if (get_type_id(result) != LMD_TYPE_ELEMENT ||
                result.element != dom_element_to_element(elem)) {
                log_error("dom_replace_child: element-text replace changed backing identity");
                return ItemNull;
            }
            dom_post_insert((DomNode*)elem, new_child);
            dom_observers_child_replace_notify((DomNode*)elem, new_child, old_child);
            dom_mutation_notify();
            return old_child_arg;
        }
    }

    if (new_child->is_element() && old_child->is_element() && elem->doc &&
        elem->doc->input) {
        DomElement* new_elem = new_child->as_element();
        DomElement* old_elem = old_child->as_element();
        int64_t old_index = dom_backed_node_index(elem, old_elem);
        if (new_elem && old_elem && old_index >= 0) {
            if (new_child->parent && new_child->parent != (DomNode*)elem) {
                dom_pre_remove(new_child);
                if (!new_child->parent->is_element() ||
                    !dom_remove_backed_child(new_child->parent->as_element(), new_child)) {
                    return ItemNull;
                }
            }
            dom_pre_remove(old_child);
            if (!dom_node_replace_in_parent(elem, old_child, new_child)) return ItemNull;
            MarkEditor editor(elem->doc, EDIT_MODE_INLINE);
            Item result = editor.dom_replace_child({.element = dom_element_to_element(elem)},
                old_index, {.element = dom_element_to_element(new_elem)});
            if (get_type_id(result) != LMD_TYPE_ELEMENT ||
                result.element != dom_element_to_element(elem)) {
                // The DOM link is committed first so the UI relink keeps the
                // removed wrapper out of a later Mark-backed reconstruction.
                log_error("dom_replace_child: inline replace changed backing identity");
                return ItemNull;
            }
            dom_post_insert((DomNode*)elem, new_child);
            dom_observers_child_replace_notify((DomNode*)elem, new_child, old_child);
            dom_mutation_notify();
            return old_child_arg;
        }
    }
    ((DomNode*)elem)->insert_before(new_child, old_child);
    dom_post_insert((DomNode*)elem, new_child);
    dom_pre_remove(old_child);
    ((DomNode*)elem)->remove_child(old_child);
    // A replacement is one childList record containing both nodes; split
    // records leave observers unable to update a replaced editor root.
    dom_observers_child_replace_notify((DomNode*)elem, new_child, old_child);
    // dom_post_insert/dom_pre_remove already supplied precise incremental
    // ledger entries; this flush must not downgrade them to a broad replace.
    dom_mutation_notify();
    return old_child_arg;
}

typedef enum JsDomChildNodePlacement {
    JS_DOM_CHILD_NODE_REPLACE,
    JS_DOM_CHILD_NODE_AFTER,
    JS_DOM_CHILD_NODE_BEFORE,
} JsDomChildNodePlacement;

typedef struct JsDomRelativeArgument {
    DomNode* node;
    uint64_t* text_root;
} JsDomRelativeArgument;

static Item dom_convert_node_arguments(Item* args, int argc, RootSpan* converted) {
    if (argc && !converted->items()) return ItemError;
    // WebIDL converts every DOMString before structural changes or insertion checks.
    for (int i = 0; i < argc; i++) {
        converted->items()[i] = args[i];
        if (!dom_unwrap_element(converted->items()[i])) {
            converted->items()[i] = js_to_string(converted->items()[i]);
            if (item_is_error(converted->items()[i])) return converted->items()[i];
        }
    }
    return make_js_undefined();
}

static Item dom_child_node_insert_relative(DomNode* node, Item* args, int argc,
                                               JsDomChildNodePlacement placement) {
    if (!node) return (Item){.item = ITEM_JS_UNDEFINED};
    if (placement == JS_DOM_CHILD_NODE_REPLACE && node->is_element() &&
        node->as_element()->doc &&
        node->as_element()->doc->root == node->as_element()) {
        if (argc != 1) return (Item){.item = ITEM_JS_UNDEFINED};
        DomNode* replacement = (DomNode*)dom_unwrap_element(args[0]);
        if (!replacement || !replacement->is_element() ||
            !dom_replace_document_element(node->as_element(),
                                              replacement->as_element())) {
            return (Item){.item = ITEM_JS_UNDEFINED};
        }
        return (Item){.item = ITEM_JS_UNDEFINED};
    }
    DomNode* parent_node = node->parent;
    DomElement* parent = parent_node ? parent_node->as_element() : nullptr;
    if (!parent || !parent->doc) return (Item){.item = ITEM_JS_UNDEFINED};

    JsDomRelativeArgument* insertion_args = nullptr;
    if (argc > 0) {
        insertion_args = (JsDomRelativeArgument*)mem_calloc(
            (size_t)argc, sizeof(JsDomRelativeArgument), MEM_CAT_JS_RUNTIME);
        if (!insertion_args) return ItemNull;
    }
    RootSpan converted((size_t)argc);
    Item status = dom_convert_node_arguments(args, argc, &converted);
    if (item_is_error(status)) {
        mem_free(insertion_args);
        return status;
    }
    DomScriptReactionScope script_reactions(parent->doc);

    // Web IDL converts every non-Node argument before changing the tree.  In
    // particular, a later throwing ToString must not leave earlier arguments
    // inserted into the document.
    for (int i = 0; i < argc; i++) {
        insertion_args[i].node = (DomNode*)dom_unwrap_element(converted.items()[i]);
        insertion_args[i].text_root = &converted.items()[i].item;
    }

    // before() keeps the receiver as the insertion reference; after() starts
    // with its following sibling so sibling moves preserve their DOM order.
    DomNode* viable_next = placement == JS_DOM_CHILD_NODE_BEFORE
        ? node : node->next_sibling;
    while (viable_next) {
        bool moved_by_arguments = false;
        for (int i = 0; i < argc; i++) {
            if (insertion_args[i].node == viable_next) {
                moved_by_arguments = true;
                break;
            }
        }
        if (!moved_by_arguments) break;
        viable_next = viable_next->next_sibling;
    }

    if (placement == JS_DOM_CHILD_NODE_REPLACE) {
        // Remove through the backing-aware path so replaceWith() cannot leave
        // a stale Mark child that a later UI relink resurrects.
        dom_pre_remove(node);
        if (!dom_remove_backed_child(parent, node)) {
            mem_free(insertion_args);
            return (Item){.item = ITEM_JS_UNDEFINED};
        }
    }

    for (int i = 0; i < argc; i++) {
        DomNode* insertion = insertion_args[i].node;
        if (!insertion) {
            Item text = {.item = *insertion_args[i].text_root};
            if (!dom_insert_text_before_child(parent, text, viable_next)) {
                mem_free(insertion_args);
                return (Item){.item = ITEM_JS_UNDEFINED};
            }
            continue;
        }
        DomDocument* source = dom_node_ancestor_document(insertion);
        if (insertion->is_element() &&
            dom_is_document_fragment_element(insertion->as_element())) {
            if (!dom_insert_fragment_children_before(parent, insertion->as_element(),
                                                     viable_next)) {
                mem_free(insertion_args);
                return (Item){.item = ITEM_JS_UNDEFINED};
            }
            continue;
        }
        if (source && source != parent->doc &&
            !dom_prepare_cross_document_insertion(insertion, parent)) {
            mem_free(insertion_args);
            return (Item){.item = ITEM_JS_UNDEFINED};
        }
        if (!dom_insert_before_child(parent, insertion, viable_next)) {
            mem_free(insertion_args);
            return (Item){.item = ITEM_JS_UNDEFINED};
        }
    }

    mem_free(insertion_args);
    dom_mutation_notify();
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item dom_replace_with_bridge(void* node_ptr, Item* args, int argc) {
    DomNode* node = (DomNode*)node_ptr;
    return dom_child_node_insert_relative(
        node, args, argc, JS_DOM_CHILD_NODE_REPLACE);
}

enum DomAdjacentSlot {
    DOM_ADJACENT_INVALID,
    DOM_ADJACENT_NO_PARENT,
    DOM_ADJACENT_READY,
};

static DomAdjacentSlot dom_adjacent_slot(DomElement* elem, const char* position,
                                         DomElement** parent, DomNode** reference) {
    if (!elem || !position || !parent || !reference) return DOM_ADJACENT_INVALID;
    *parent = nullptr;
    *reference = nullptr;
    if (str_icmp_cstr(position, "beforebegin") == 0) {
        *parent = elem->parent ? elem->parent->as_element() : nullptr;
        *reference = (DomNode*)elem;
    } else if (str_icmp_cstr(position, "afterbegin") == 0) {
        *parent = elem;
        *reference = elem->first_child;
    } else if (str_icmp_cstr(position, "beforeend") == 0) {
        *parent = elem;
    } else if (str_icmp_cstr(position, "afterend") == 0) {
        *parent = elem->parent ? elem->parent->as_element() : nullptr;
        *reference = elem->next_sibling;
    } else {
        return DOM_ADJACENT_INVALID;
    }
    return *parent ? DOM_ADJACENT_READY : DOM_ADJACENT_NO_PARENT;
}

extern "C" Item dom_insert_adjacent_element_bridge(void* elem_ptr, Item position_arg,
                                                      Item new_node_arg) {
    DomElement* elem = (DomElement*)elem_ptr;
    if (!elem) return ItemNull;
    const char* position = fn_to_cstr(position_arg);
    DomNode* new_node = (DomNode*)dom_unwrap_element(new_node_arg);
    if (!dom_is_document_element_child(new_node)) {
        return dom_raise_type_error("insertAdjacentElement requires an Element");
    }
    DomElement* parent = nullptr;
    DomNode* reference = nullptr;
    DomAdjacentSlot slot = dom_adjacent_slot(elem, position, &parent, &reference);
    if (slot == DOM_ADJACENT_INVALID) {
        return dom_raise_named("SyntaxError", "Invalid adjacent position");
    }
    if (slot == DOM_ADJACENT_NO_PARENT) return ItemNull;
    if (!dom_document_can_append(parent, new_node)) {
        return dom_raise_named("HierarchyRequestError", "Document cannot have this child");
    }
    // The shared insertion path adopts cross-document nodes and keeps the
    // backing tree, lifecycle pins, and sibling chain in one transaction.
    return dom_insert_before_bridge(parent, new_node_arg,
        reference ? dom_wrap_element(reference) : ItemNull);
}

extern "C" Item dom_insert_adjacent_html_bridge(void* elem_ptr, Item position_arg,
                                                   Item html_arg) {
    DomElement* elem = (DomElement*)elem_ptr;
    if (!elem || !elem->doc) return ItemNull;
    RootFrame roots(6);
    Rooted<Item> position(roots, position_arg), markup(roots, html_arg);
    Rooted<Item> owner(roots, dom_wrap_element(elem)), parent(roots, ItemNull);
    Rooted<Item> fragment(roots, ItemNull), reference(roots, ItemNull);
    position.set(js_to_string(position.get()));
    JS_RETURN_IF_ERROR(position.get());
    markup.set(js_to_string(markup.get()));
    JS_RETURN_IF_ERROR(markup.get());
    DomElement* target_parent = nullptr;
    DomNode* ref_node = nullptr;
    DomAdjacentSlot slot = dom_adjacent_slot(elem, fn_to_cstr(position.get()), &target_parent, &ref_node);
    if (slot == DOM_ADJACENT_INVALID) {
        return dom_raise_named("SyntaxError", "Invalid adjacent position");
    }
    if (slot == DOM_ADJACENT_NO_PARENT ||
        (target_parent->doc && target_parent->doc->js.doc_node == target_parent))
        return dom_raise_named("NoModificationAllowedError", "Adjacent HTML requires an element or fragment parent");
    parent.set(dom_wrap_element(target_parent));
    if (ref_node) reference.set(dom_wrap_element(ref_node));
    fragment.set(dom_parse_insertion_fragment(parent.get(), markup.get(), DomFragmentScriptMode::inert));
    JS_RETURN_IF_ERROR(fragment.get());
    if (fragment.get().item == ITEM_NULL) return ItemNull;
    // raw sibling links bypass backing edits, stylesheet activation, observers and custom-element reactions.
    Item result = dom_insert_before_bridge(target_parent, fragment.get(), reference.get());
    JS_RETURN_IF_ERROR(result);
    return make_js_undefined();
}

static Item dom_insert_text_value_before_child(DomElement* parent, Item value,
                                                DomNode* reference) {
    RootFrame roots(1);
    Rooted<Item> text(roots, js_to_string(value));
    if (item_is_error(text.get())) return text.get();
    return dom_insert_text_before_child(parent, text.get(), reference)
        ? make_js_undefined() : ItemNull;
}

static Item dom_insert_adjacent_text_bridge(DomElement* elem, Item position_arg,
                                             Item text_arg) {
    if (!elem) return ItemNull;
    DomElement* parent = nullptr;
    DomNode* reference = nullptr;
    DomAdjacentSlot slot = dom_adjacent_slot(elem, fn_to_cstr(position_arg),
                                              &parent, &reference);
    if (slot == DOM_ADJACENT_INVALID) {
        return dom_raise_named("SyntaxError", "Invalid adjacent position");
    }
    if (slot == DOM_ADJACENT_NO_PARENT) return make_js_undefined();
    if (parent->doc && parent->doc->js.doc_node == parent) {
        return dom_raise_named("HierarchyRequestError", "Document cannot have text children");
    }
    return dom_insert_text_value_before_child(parent, text_arg, reference);
}

extern "C" Item dom_append_variadic_bridge(void* elem_ptr, Item* args, int argc) {
    DomElement* elem = (DomElement*)elem_ptr;
    if (!elem) return (Item){.item = ITEM_JS_UNDEFINED};
    RootSpan converted((size_t)argc);
    JS_RETURN_IF_ERROR(dom_convert_node_arguments(args, argc, &converted));
    args = converted.items();
    DomScriptReactionScope script_reactions(elem->doc);
    bool pending_node_notification = false;
    for (int i = 0; i < argc; i++) {
        DomNode* child_node = (DomNode*)dom_unwrap_element(args[i]);
        if (child_node) {
            if (dom_host_including_contains(child_node, elem)) {
                return dom_insertion_ancestor_error();
            }
            if (child_node->is_element()) {
                DomElement* child_elem = child_node->as_element();
                if (child_elem->tag_name() &&
                    strcmp(child_elem->tag_name(), "#document-fragment") == 0) {
                    if (!dom_append_fragment_children(elem, child_elem)) {
                        return (Item){.item = ITEM_JS_UNDEFINED};
                    }
                    continue;
                }
            }
            // ParentNode.append is the path used by DOMParser consumers such
            // as HTMX; it must adopt foreign nodes before relinking them.
            if (!dom_prepare_cross_document_insertion(child_node, elem)) {
                return (Item){.item = ITEM_JS_UNDEFINED};
            }
            bool inserted = false;
            if (child_node->is_element()) {
                inserted = dom_append_backed_element(elem, child_node);
            } else if (child_node->is_text()) {
                dom_pre_remove_if_attached(child_node);
                inserted = dom_insert_backed_text(
                    elem, child_node->as_text(), nullptr);
            } else {
                inserted = dom_detach_dom_node(child_node) &&
                    ((DomNode*)elem)->append_child(child_node);
            }
            if (!inserted) return (Item){.item = ITEM_JS_UNDEFINED};
            dom_post_insert((DomNode*)elem, child_node);
            pending_node_notification = true;
        } else {
            // string insertion must update backing storage and invalidate its
            // containing flow; a target-less batch notification cannot do that.
            Item inserted = dom_insert_text_value_before_child(elem, args[i], nullptr);
            if (item_is_error(inserted)) return inserted;
            if (inserted.item == ItemNull.item) return make_js_undefined();
        }
    }
    if (pending_node_notification) dom_mutation_notify();
    return (Item){.item = ITEM_JS_UNDEFINED};
}

static Item dom_replace_children(Item parent_item, Item* args, int argc) {
    RootSpan converted((size_t)argc);
    RootFrame roots(4);
    Rooted<Item> parent_root(roots, parent_item), fragment_root(roots, ItemNull);
    Rooted<Item> added_root(roots, ItemNull), removed_root(roots, ItemNull);
    Item status = dom_convert_node_arguments(args, argc, &converted);
    JS_RETURN_IF_ERROR(status);
    DomElement* parent = (DomElement*)dom_unwrap_element(parent_root.get());
    if (!parent || !parent->doc) return make_js_undefined();
    DomScriptReactionScope script_reactions(parent->doc);
    DomNode* insertion = argc == 1 ? (DomNode*)dom_unwrap_element(converted.items()[0]) : nullptr;
    bool is_fragment = insertion && insertion->is_element() &&
        dom_is_document_fragment_element(insertion->as_element());
    if (!insertion) {
        fragment_root.set(dom_create_document_fragment(parent->doc));
        if (fragment_root.get().item == ITEM_NULL) return ItemError;
        status = dom_append_variadic_bridge(dom_unwrap_element(fragment_root.get()), converted.items(), argc);
        JS_RETURN_IF_ERROR(status);
        insertion = (DomNode*)dom_unwrap_element(fragment_root.get());
        is_fragment = true;
    }
    if (dom_host_including_contains(insertion, parent)) return dom_insertion_ancestor_error();
    bool document = parent == parent->doc->js.doc_node;
    int elements = 0, doctypes = 0;
    for (DomNode* child = is_fragment ? insertion->as_element()->first_child.get() : insertion;
         child; child = is_fragment ? child->next_sibling.get() : nullptr) {
        bool element = child->is_element() && !dom_is_document_fragment_element(child->as_element());
        bool doctype = child->node_type == DOM_NODE_DOCTYPE;
        if ((!element && !child->is_text() && !doctype && child->node_type != DOM_NODE_COMMENT) ||
            (document && ((child->is_text()) || (element && ++elements > 1) ||
                (doctype && (++doctypes > 1 || elements)))) || (!document && doctype)) {
            return dom_raise_named("HierarchyRequestError", "Invalid replacement children");
        }
    }

    // snapshots pin removed wrappers through backing-tree edits and observer delivery (D6.3.3).
    added_root.set(dom_observers_node_snapshot(
        is_fragment ? insertion->as_element()->first_child.get() : insertion, is_fragment));
    removed_root.set(dom_observers_node_snapshot(parent->first_child, true));
    if (!is_fragment) {
        fragment_root.set(dom_create_document_fragment(parent->doc));
        if (fragment_root.get().item == ITEM_NULL) return ItemError;
        status = dom_append_variadic_bridge(dom_unwrap_element(fragment_root.get()), converted.items(), 1);
        JS_RETURN_IF_ERROR(status);
        insertion = (DomNode*)dom_unwrap_element(fragment_root.get());
    }
    dom_collapse_selection_before_child_replace(parent, "replaceChildren");
    while (parent->first_child) {
        DomNode* child = parent->first_child;
        dom_pre_remove(child);
        if (!dom_remove_backed_child(parent, child)) return ItemError;
    }
    if (!dom_insert_fragment_children_before(parent, insertion->as_element(), nullptr, false)) return ItemError;
    dom_document_refresh_root(parent);
    dom_observers_children_replace_notify(parent, added_root.get(), removed_root.get());
    dom_mutation_notify();
    return make_js_undefined();
}

static void dom_replace_selected_content(DomElement* target, DomElement* option) {
    // Build the complete snapshot off-tree before publishing a child replacement.
    RootFrame roots(2);
    Rooted<Item> target_root(roots, dom_wrap_element(target));
    Rooted<Item> fragment_root(roots, dom_create_document_fragment(target->doc));
    DomElement* fragment = (DomElement*)dom_unwrap_element(fragment_root.get());
    if (!fragment) return;
    for (DomNode* child = option ? option->first_child.get() : nullptr; child; child = child->next_sibling) {
        if (!dom_selected_content_include_child(child)) continue;
        DomNode* clone = dom_clone_node_into_document(child, target->doc, true,
                                                     dom_selected_content_include_child);
        if (!clone || !dom_append_backed_child(fragment, clone, false)) {
            log_error("selectedcontent: could not clone selected option children");
            return;
        }
    }
    Item argument = fragment_root.get();
    if (item_is_error(dom_replace_children(target_root.get(), &argument, 1)))
        log_error("selectedcontent: could not replace mirrored children");
}

static bool dom_selected_content_stops_at(DomElement* element) {
    if (!element) return false;
    NameId tag = element->tag();
    return (tag == MARKUP_NAME_SELECT || tag == MARKUP_NAME_OPTION || tag == MARKUP_NAME_TEMPLATE) &&
        dom_element_is_html_tag(element, tag);
}

static DomElement* dom_next_selected_content(DomElement* select, DomElement* previous) {
    DomNode* node = previous ? dom_next_after_subtree(select, previous) : select->first_child.get();
    while (node) {
        DomElement* element = node->as_element();
        if (dom_is_selected_content(element)) return element;
        node = element && !dom_selected_content_stops_at(element) && element->first_child
            ? element->first_child.get() : dom_next_after_subtree(select, node);
    }
    return nullptr;
}

static void dom_update_selected_content(DomElement* select, bool initialize) {
    if (!dom_realm_active() || !select || !select->doc) return;
    if (select->rare_ext) {
        select->rare_ext->selected_content_pending = false;
        select->rare_ext->selected_content_reset_pending = false;
    }
    if (select->has_attribute("multiple")) return;
    for (DomNode* ancestor = select->parent; ancestor; ancestor = ancestor->parent) {
        if (dom_selected_content_stops_at(ancestor->as_element()) ||
            dom_is_selected_content(ancestor->as_element())) return;
    }
    DomElement* mirror = dom_next_selected_content(select, nullptr);
    if (!mirror) return;
    if (initialize) _select_normalize_native(select);
    int64_t seen = 0;
    DomElement* selected = dom_find_select_option(select, true, 0, &seen);
    for (; mirror; mirror = dom_next_selected_content(select, mirror)) {
        if (selected || mirror->first_child) dom_replace_selected_content(mirror, selected);
    }
}

static Item dom_deliver_selected_content(Item env_item) {
    JS_ENV_UNPACK(env, env_item);
    DomElement* select = (DomElement*)dom_unwrap_element(env[0]);
    if (!select || !select->rare_ext || !select->rare_ext->selected_content_pending) return ItemNull;
    bool reset = select->rare_ext->selected_content_reset_pending;
    select->rare_ext->selected_content_pending = false;
    select->rare_ext->selected_content_reset_pending = false;
    if (dom_node_is_connected(select)) {
        if (reset) _select_ask_for_reset(select);
        else dom_update_selected_content(select, true);
    }
    return ItemNull;
}

static void dom_queue_selected_content(DomElement* select, bool reset) {
    if (!select || select->has_attribute("multiple") || !dom_next_selected_content(select, nullptr)) return;
    DomStyleRareExt* state = select->ensure_rare_ext();
    if (!state) return;
    state->selected_content_reset_pending |= reset;
    if (state->selected_content_pending) return;
    state->selected_content_pending = true;
    Item values[] = {dom_wrap_element(select)};
    js_schedule_native_env(dom_schedule_microtask, dom_deliver_selected_content, 0, values, 1);
}

static void dom_note_selected_content_mutation(DomNode* root, bool inserting) {
    if (!root || !root->is_element() || !dom_realm_active()) return;
    for (DomNode* ancestor = root->parent; ancestor; ancestor = ancestor->parent) {
        DomElement* element = ancestor->as_element();
        // Changes to the snapshot or an option's own contents do not refresh it.
        if (dom_is_selected_content(element) || dom_element_is_html_tag(element, MARKUP_NAME_OPTION))
            return;
    }
    for (DomNode* node = root; node;) {
        DomElement* element = node->as_element();
        bool option = dom_element_is_html_tag(element, MARKUP_NAME_OPTION);
        bool mirror = dom_is_selected_content(element);
        if (option) dom_queue_selected_content(dom_select_option_owner(element), true);
        if (mirror && inserting) dom_queue_selected_content(_nearest_select_for_node(node), false);
        bool descend = element && !option && !mirror && !dom_element_is_html_tag(element, MARKUP_NAME_TEMPLATE);
        node = descend && element->first_child ? element->first_child.get()
            : dom_next_after_subtree(root, node);
    }
}

static void dom_initialize_selected_content(DomDocument* doc) {
    if (!doc || !doc->root || doc->js.selected_content_initialized) return;
    doc->js.selected_content_initialized = true;
    DomNode* root = doc->root;
    for (DomNode* node = root; node;) {
        DomElement* element = node->as_element();
        if (dom_element_is_html_tag(element, MARKUP_NAME_SELECT)) dom_update_selected_content(element, true);
        node = element && !dom_selected_content_stops_at(element) && element->first_child
            ? element->first_child.get() : dom_next_after_subtree(root, node);
    }
}

extern "C" Item dom_prepend_variadic_bridge(void* elem_ptr, Item* args, int argc) {
    DomElement* elem = (DomElement*)elem_ptr;
    if (!elem) return (Item){.item = ITEM_JS_UNDEFINED};
    RootSpan converted((size_t)argc);
    JS_RETURN_IF_ERROR(dom_convert_node_arguments(args, argc, &converted));
    args = converted.items();
    DomScriptReactionScope script_reactions(elem->doc);
    DomNode* ref = elem->first_child;
    bool pending_node_notification = false;
    for (int i = 0; i < argc; i++) {
        DomNode* child_node = (DomNode*)dom_unwrap_element(args[i]);
        if (child_node) {
            if (dom_host_including_contains(child_node, elem)) {
                return dom_insertion_ancestor_error();
            }
            if (child_node->is_element() &&
                dom_is_document_fragment_element(child_node->as_element())) {
                if (!dom_insert_fragment_children_before(elem,
                                                         child_node->as_element(), ref)) {
                    return (Item){.item = ITEM_JS_UNDEFINED};
                }
                continue;
            }
            if (!dom_prepare_cross_document_insertion(child_node, elem)) {
                return (Item){.item = ITEM_JS_UNDEFINED};
            }
            bool inserted = false;
            if (child_node->is_element()) {
                inserted = dom_insert_before_child(elem, child_node, ref);
            } else if (child_node->is_text()) {
                dom_pre_remove_if_attached(child_node);
                inserted = dom_insert_backed_text(
                    elem, child_node->as_text(), ref);
            } else {
                inserted = dom_detach_dom_node(child_node) &&
                    ((DomNode*)elem)->insert_before(child_node, ref);
            }
            if (!inserted) return (Item){.item = ITEM_JS_UNDEFINED};
            dom_post_insert((DomNode*)elem, child_node);
            pending_node_notification = true;
            if (elem->tag() == MARKUP_NAME_SELECT && child_node->is_element() &&
                child_node->as_element()->tag() == MARKUP_NAME_OPTION) {
                DomElement* child_elem = child_node->as_element();
                if (_get_selectedness(child_elem) && !elem->has_attribute("multiple")) {
                    _select_select_only_option(elem, child_elem);
                } else {
                    _select_ask_for_reset(elem);
                }
            }
        } else {
            Item inserted = dom_insert_text_value_before_child(elem, args[i], ref);
            if (item_is_error(inserted)) return inserted;
            if (inserted.item == ItemNull.item) return make_js_undefined();
        }
    }
    if (pending_node_notification) dom_mutation_notify();
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// ---------------------------------------------------------------------------
// Node and tree operation rows.
//
// These were arms of the ordinal executor below, reached only by walking its
// if-chain, while the catalog rows that name them went *back* through that same
// executor (`dom_fp_append_child` was `dom_op1(parent, APPEND_CHILD, child)`).
// The row is the operation now and the arm delegates to it, so neither door
// pays a dispatch scan to reach a one-call bridge.
// ---------------------------------------------------------------------------

// Element-only operations share one receiver check; Node-level ones below take
// any node kind and so do not use it.
static DomElement* dom_op_element(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    return node ? node->as_element() : nullptr;
}

extern "C" Item dom_core_create_from_markup(Item context, Item markup) {
    RootFrame roots(2);
    Rooted<Item> owner(roots, context);
    Rooted<Item> source(roots, markup);
    auto* parent = dom_op_element(owner.get());
    if (!parent || !parent->doc || get_type_id(source.get()) != LMD_TYPE_ELEMENT)
        return ItemNull;
    // copy typed attributes into an independent DOM occurrence (D5.5.2).
    auto* node = dom_build_fragment_node(source.get(), parent->doc, parent, DomFragmentScriptMode::inert, false);
    return node ? dom_wrap_element(node) : ItemNull;
}

extern "C" Item dom_core_append_child(Item parent, Item child) {
    DomElement* elem = dom_op_element(parent);
    return elem ? dom_append_child_bridge((void*)elem, child) : ItemNull;
}

extern "C" Item dom_core_remove_child_op(Item parent, Item child) {
    DomElement* elem = dom_op_element(parent);
    return elem ? dom_remove_child_bridge((void*)elem, child) : ItemNull;
}

extern "C" Item dom_core_insert_before_op(Item parent, Item node, Item ref) {
    DomElement* elem = dom_op_element(parent);
    return elem ? dom_insert_before_bridge((void*)elem, node, ref) : ItemNull;
}

extern "C" Item dom_core_replace_child(Item parent, Item new_node, Item old_node) {
    DomElement* elem = dom_op_element(parent);
    return elem ? dom_replace_child_bridge(elem, new_node, old_node) : ItemNull;
}

extern "C" Item dom_core_clone_node(Item n, Item deep) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (DomAttr* attribute = node ? node->as_attribute() : nullptr) {
        DomAttr* clone = dom_attribute_node_create(attribute->doc, attribute->namespace_uri,
            attribute->qualified_name, {attribute->value, attribute->value_length});
        if (clone) clone->owner_changed = dom_attribute_node_owner_changed;
        return clone ? dom_wrap_element(clone) : ItemNull;
    }
    // The row always carries a `deep` argument, so the bridge's "was it
    // supplied" flag is unconditionally true here -- matching what the ordinal
    // path passed (argc == 1). Deriving it from undefined-ness instead would
    // make dom.clone(n, null) and cloneNode() disagree about shallowness.
    return node ? dom_clone_node_bridge(node, deep, true) : ItemNull;
}

extern "C" Item dom_core_normalize(Item n) {
    DomElement* elem = dom_op_element(n);
    return elem ? dom_normalize_bridge((void*)elem) : ItemNull;
}

extern "C" Item dom_core_has_child_nodes(Item n) {
    DomElement* elem = dom_op_element(n);
    return (Item){.item = b2it(elem && dom_first_script_visible_child(elem) ? 1 : 0)};
}

extern "C" Item dom_core_scroll_into_view_op(Item n) {
    DomElement* elem = dom_op_element(n);
    // Preserve the Lambda package's one-argument native export while the JS
    // method uses its separate catalog entry to receive alignment options.
    return elem ? dom_scroll_into_view_with_options(elem, nullptr, 0) : ItemNull;
}

extern "C" Item dom_core_scroll_into_view_options_op(Item n, Item options) {
    DomElement* elem = dom_op_element(n);
    return elem ? dom_scroll_into_view_with_options(elem, &options, 1) : ItemNull;
}

extern "C" Item dom_core_scroll_into_view_if_needed_op(Item n,
                                                         Item center_if_needed) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    dom_queue_scroll_into_view(elem, center_if_needed.item != ITEM_FALSE, true);
    return make_js_undefined();
}

// Node-level: valid on text and comment receivers too, so no element check.
extern "C" Item dom_core_contains_op(Item a, Item b) { return dom_contains(a, b); }
extern "C" Item dom_core_equal_node(Item a, Item b)  { return dom_is_equal_node(a, b); }
extern "C" Item dom_core_same_node_op(Item a, Item b) { return dom_is_same_node(a, b); }
extern "C" Item dom_core_dispatch_op(Item n, Item event) {
    return dom_dispatch_event_bridge(n, event);
}

// ---------------------------------------------------------------------------
// Attribute rows. The bodies were arms of the executor below and the catalog
// rows that name them were `dom_opN` round-trips back into it; the row is the
// operation now and the arm delegates here.
// ---------------------------------------------------------------------------

extern "C" Item dom_core_get_attribute(Item n, Item name) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    const char* attr_name = fn_to_cstr(name);
    if (!attr_name || dom_identifier_has_nul(name)) return ItemNull;
    if (dom_is_internal_attr(attr_name)) return ItemNull;
    StrView value = elem->get_attribute_view(attr_name);
    if (value.str) return dom_string_from_view(value);
    if (elem->has_attribute(attr_name))
        return js_name_item("");
    return ItemNull;
}

static void dom_attribute_value_did_set(DomElement* elem, const char* attr_name,
        StrView value, StrView old_value) {
    // neutral and reflected writes run the same attribute side effects.
    dom_after_set_attribute(elem, attr_name, value.str);
    dom_notify_mutation_detail_n(DOM_JS_MUTATION_ATTRIBUTE, elem, elem->parent,
                                 attr_name, old_value.str, old_value.length);
}

extern "C" Item dom_core_set_attribute(Item n, Item name, Item value) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    RootFrame roots(3);
    Rooted<Item> receiver(roots, n), key(roots, name), converted(roots, js_to_string(value));
    JS_RETURN_IF_ERROR(converted.get());
    const char* attr_name = fn_to_cstr(key.get());
    if (dom_identifier_has_nul(key.get()))
        return dom_raise_exception("InvalidCharacterError", "Invalid attribute name");
    if (!attr_name || dom_is_internal_attr(attr_name)) return ItemNull;
    StrView attr_val = dom_item_text_view(converted.get());
    if (dom_try_set_attribute_without_layout(elem, attr_name, attr_val)) return ItemNull;
    DomAttributeOldValue old_value(elem, attr_name);
    const char* local = nullptr;
    const char* uri = old_value.get() ? dom_element_attribute_namespace_uri(elem, attr_name, &local) : "";
    if (!elem->set_attribute(attr_name, attr_val)) return ItemNull;
    // an ordinary write changes an existing Attr's value without changing its namespace.
    if ((uri && *uri) || strchr(attr_name, ':'))
        dom_element_record_namespaced_attribute(elem, uri ? uri : "", attr_name, attr_val);
    dom_attribute_value_did_set(elem, attr_name, attr_val, old_value.view());
    return ItemNull;
}

extern "C" Item dom_core_remove_attribute(Item n, Item name) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    const char* attr_name = fn_to_cstr(name);
    if (!attr_name || dom_identifier_has_nul(name)) return ItemNull;
    // absent attributes must not enqueue mutations or invalidate layout.
    if (!elem->has_attribute(attr_name)) return ItemNull;
    DomAttributeOldValue old_value(elem, attr_name);
    elem->remove_attribute(attr_name);
    dom_cssom_owner_attribute_changed(elem, attr_name);
    dom_clear_direct_element_ref(elem, attr_name);
    dom_clear_event_attr_expando(elem, attr_name);
    dom_reinit_behavior_if_constraint_attr(elem, attr_name);
    if (_is_tag(elem, "select") && str_icmp_cstr(attr_name, "multiple") == 0) {
        _select_ask_for_reset(elem);
    }
    dom_notify_mutation_detail_n(DOM_JS_MUTATION_ATTRIBUTE, elem, elem->parent,
                                 attr_name, old_value.get(), old_value.view().length);
    return ItemNull;
}

extern "C" Item dom_fp_has_attributes(Item n) {
    DomAttributeIterator iterator = dom_element_attribute_iterator(dom_op_element(n));
    DomAttributeView attribute;
    // use the live namespace-aware list; internal bookkeeping is not a DOM attribute.
    while (dom_element_next_attribute(&iterator, &attribute)) {
        if (!dom_is_internal_attr(attribute.qualified_name)) return (Item){.item = ITEM_TRUE};
    }
    return (Item){.item = ITEM_FALSE};
}

extern "C" Item dom_core_attribute_names(Item n) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    Array* arr = (Array*)heap_calloc(sizeof(Array), LMD_TYPE_ARRAY);
    arr->type_id = LMD_TYPE_ARRAY;
    arr->items = nullptr;
    arr->length = 0;
    arr->capacity = 0;
    Item arr_item = (Item){.array = arr};
    int attr_count = 0;
    const char** attr_names = elem->attribute_names(&attr_count);
    for (int i = 0; attr_names && i < attr_count; i++) {
        if (dom_is_internal_attr(attr_names[i])) continue;
        js_array_push(arr_item, js_name_item(attr_names[i]));
    }
    return arr_item;
}

// ---------------------------------------------------------------------------
// Selector-matching rows. Each parses its selector into a per-call scratch
// query and raises a SyntaxError for an invalid one, so the raise is the
// row's, not the dispatcher's -- both doors see the same error.
// ---------------------------------------------------------------------------

// False leaves the row's early result in *early: `empty` for a missing
// receiver or text, a SyntaxError for an invalid selector list.
static bool dom_selector_query_prepare(SelectorQueryScratch* query, DomElement* elem,
                                       Item selector, Item empty, Item* early) {
    *early = empty;
    const char* sel_text = elem ? dom_to_dom_string_cstr(selector) : nullptr;
    if (!sel_text || !elem->doc) return false;
    if (!query->parse_list(sel_text)) {
        if (query->pool) *early = dom_throw_syntax_error("Invalid selector");
        return false;
    }
    query->matcher = dom_create_selector_matcher(elem->doc, query->pool);
    // CSS Selectors defines :scope relative to the Element query receiver.
    // Without this binding, jQuery's scoped relative selectors match no descendants.
    selector_matcher_set_scope_element(query->matcher, elem);
    return true;
}

extern "C" Item dom_core_query_selector(Item n, Item selector) {
    DomElement* elem = dom_op_element(n);
    SelectorQueryScratch query;
    Item early = ItemNull;
    if (!dom_selector_query_prepare(&query, elem, selector, ItemNull, &early)) return early;
    DomElement* found = selector_matcher_query_group(
        query.matcher, query.group, elem, false);
    return found ? dom_wrap_element(found) : ItemNull;
}

extern "C" Item dom_core_query_selector_all(Item n, Item selector) {
    DomElement* elem = dom_op_element(n);
    SelectorQueryScratch query;
    Item early = ItemNull;
    if (!dom_selector_query_prepare(&query, elem, selector, ItemNull, &early)) return early;
    RootFrame roots(1);
    Rooted<Item> items(roots, js_array_new(0));
    ArrayList* results = arraylist_new(16);
    if (results) {
        selector_matcher_query_group(
            query.matcher, query.group, elem, false, results);
        for (int i = 0; i < results->length; i++) {
            js_array_push(items.get(),
                dom_wrap_element((DomElement*)results->data[i]));
        }
        arraylist_free(results);
    }
    return dom_static_node_list_from_array(items.get());
}

extern "C" Item dom_core_matches(Item n, Item selector) {
    DomElement* elem = dom_op_element(n);
    SelectorQueryScratch query;
    Item early = (Item){.item = ITEM_FALSE};
    if (!dom_selector_query_prepare(&query, elem, selector, early, &early)) return early;
    MatchResult result;
    bool matched = selector_matcher_matches_group(query.matcher, query.group, elem, &result);
    return (Item){.item = b2it(matched ? 1 : 0)};
}

extern "C" Item dom_core_closest(Item n, Item selector) {
    DomElement* elem = dom_op_element(n);
    SelectorQueryScratch query;
    Item early = ItemNull;
    if (!dom_selector_query_prepare(&query, elem, selector, ItemNull, &early)) return early;
    MatchResult mresult;
    DomElement* current = elem;
    while (current) {
        if (selector_matcher_matches_group(query.matcher, query.group, current, &mresult)) {
            return dom_wrap_element(current);
        }
        DomNode* parent = current->parent;
        current = (parent && parent->is_element()) ? parent->as_element() : nullptr;
    }
    return ItemNull;
}

extern "C" Item dom_core_get_element_by_id(Item n, Item id_item) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    DomElement* found = dom_find_source_element_by_id(elem, dom_item_text_view(id_item));
    return found ? dom_wrap_element(found) : ItemNull;
}

// ---------------------------------------------------------------------------
// Character-data, geometry and scroll rows — the last of the `dom_opN`
// round-trips. `scroll_operation_bridge` still takes an ordinal, but there it
// is a *parameter* telling the bridge which of scroll/scrollTo/scrollBy this
// is, not a selector into the dispatcher below.
// ---------------------------------------------------------------------------

extern "C" Item dom_core_set_node_value(Item n, Item data) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node) return ItemNull;
    if (!node->is_text()) {
        if (node->is_comment() || node->as_attribute()) {
            // Use the shared property setter for Comment and Attr mutation records.
            JS_RETURN_IF_ERROR(dom_set_property_impl(n, js_name_item("nodeValue"), data));
        }
        return ItemNull;
    }
    // replaceData(0, +inf, data): the spec clamps count to the data length, so
    // one call rewrites the whole node value with a single mutation record.
    Item zero = { .item = i2it(0) };
    Item all = { .item = i2it(INT_MAX) };
    return dom_text_replace_data_method(node->as_text(), zero, all, data);
}

extern "C" Item dom_core_bounding_box(Item n) {
    DomElement* elem = dom_op_element(n);
    return elem ? dom_get_bounding_client_rect_bridge((void*)elem) : ItemNull;
}

extern "C" Item dom_core_client_rects(Item n) {
    DomElement* elem = dom_op_element(n);
    return elem ? dom_get_client_rects_bridge((void*)elem) : ItemNull;
}

extern "C" Item dom_core_set_scroll_state(Item n, Item x, Item y) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    Item scroll_args[2] = { x, y };
    return dom_scroll_operation_bridge(n, JUBE_DOM_SCROLL_TO, scroll_args, 2);
}

extern "C" Item dom_fp_remove(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    return node ? dom_remove_bridge((void*)node) : ItemNull;
}

// ---------------------------------------------------------------------------
// CharacterData rows. Each was an `is_text()`-guarded arm doing argc padding
// around one call to a dom_text_*_method; the guard and the padding are the
// row's now, so the arm is a delegation and the operation has a name.
// ---------------------------------------------------------------------------

static DomText* dom_op_text(Item n) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    return node && node->is_text() ? node->as_text() : nullptr;
}

extern "C" Item dom_core_replace_data(Item n, Item offset, Item count, Item data) {
    DomText* text = dom_op_text(n);
    return text ? dom_text_replace_data_method(text, offset, count, data) : ItemNull;
}

extern "C" Item dom_core_insert_data(Item n, Item offset, Item data) {
    DomText* text = dom_op_text(n);
    return text ? dom_text_insert_data_method(text, offset, data) : ItemNull;
}

extern "C" Item dom_core_append_data(Item n, Item data) {
    DomText* text = dom_op_text(n);
    return text ? dom_text_append_data_method(text, data) : ItemNull;
}

extern "C" Item dom_core_delete_data(Item n, Item offset, Item count) {
    DomText* text = dom_op_text(n);
    return text ? dom_text_delete_data_method(text, offset, count) : ItemNull;
}

extern "C" Item dom_core_substring_data(Item n, Item offset, Item count) {
    DomText* text = dom_op_text(n);
    return text ? dom_text_substring_data_method(text, offset, count) : ItemNull;
}

extern "C" Item dom_core_split_text(Item n, Item offset) {
    DomText* text = dom_op_text(n);
    return text ? dom_text_split_method(text, offset) : ItemNull;
}

// ---------------------------------------------------------------------------
// Namespaced-attribute and predicate rows.
// ---------------------------------------------------------------------------


extern "C" Item dom_core_get_attribute_ns(Item n, Item ns, Item local) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    const char* namespace_uri = fn_to_cstr(ns);
    const char* local_name = fn_to_cstr(local);
    if (!local_name || dom_identifier_has_nul(local) || dom_identifier_has_nul(ns)) return ItemNull;
    StrView value = {};
    value.str = dom_element_attribute_value_ns(elem, namespace_uri, local_name, &value.length);
    return dom_string_from_view(value);
}

static DomAttr* dom_attribute_from_item(Item item) {
    DomNode* node = (DomNode*)dom_unwrap_element(item);
    return node ? node->as_attribute() : nullptr;
}

static Item dom_set_attribute_ns_value(Item n, Item ns, Item qname, Item value_arg,
    StrView replaced_value, bool replace_name = false);

static Item dom_coerce_attribute_ns_names(Rooted<Item>& namespace_uri, Rooted<Item>& local_name) {
    if (namespace_uri.get().item != ITEM_NULL && !is_js_undefined(namespace_uri.get())) {
        namespace_uri.set(js_to_string(namespace_uri.get()));
        JS_RETURN_IF_ERROR(namespace_uri.get());
    }
    local_name.set(js_to_string(local_name.get()));
    return local_name.get();
}

extern "C" Item dom_core_has_attribute_ns(Item n, Item ns, Item local) {
    JS_ROOTS(roots, owner, n, namespace_uri, ns, local_name, local);
    JS_RETURN_IF_ERROR(dom_coerce_attribute_ns_names(namespace_uri, local_name));
    if (dom_identifier_has_nul(namespace_uri.get()) || dom_identifier_has_nul(local_name.get()))
        return (Item){.item = ITEM_FALSE};
    // Presence uses the exact expanded name, including attributes with empty values.
    const char* qualified = dom_element_find_qualified_attribute(dom_op_element(owner.get()),
        fn_to_cstr(namespace_uri.get()), fn_to_cstr(local_name.get()));
    return (Item){.item = b2it(qualified && !dom_is_internal_attr(qualified))};
}

extern "C" Item dom_core_get_attribute_node(Item n, Item name) {
    DomElement* element = dom_op_element(n);
    if (!element) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> name_root(roots, js_to_string(name));
    JS_RETURN_IF_ERROR(name_root.get());
    if (dom_identifier_has_nul(name_root.get())) return ItemNull;
    return dom_collection_attribute_item(element, fn_to_cstr(name_root.get()));
}

extern "C" Item dom_core_get_attribute_node_ns(Item n, Item ns, Item name) {
    DomElement* element = dom_op_element(n);
    if (!element) return ItemNull;
    RootFrame roots(3);
    Rooted<Item> name_root(roots, name), namespace_root(roots, ns);
    JS_RETURN_IF_ERROR(dom_coerce_attribute_ns_names(namespace_root, name_root));
    if (dom_identifier_has_nul(name_root.get()) || dom_identifier_has_nul(namespace_root.get())) return ItemNull;
    const char* uri = fn_to_cstr(namespace_root.get());
    DomAttr* attribute = dom_element_attribute_node_ns(element, uri ? uri : "", fn_to_cstr(name_root.get()));
    if (!attribute) return ItemNull;
    attribute->owner_changed = dom_attribute_node_owner_changed;
    return dom_wrap_element(attribute);
}

extern "C" Item dom_core_set_attribute_node(Item n, Item attr_item) {
    DomElement* element = dom_op_element(n);
    DomAttr* attribute = dom_attribute_from_item(attr_item);
    if (!element || !attribute) return dom_raise_type_error("An Attr node is required");
    if (attribute->owner_element && attribute->owner_element != element)
        return dom_raise_exception("InUseAttributeError", "The attribute already belongs to another element");
    RootFrame roots(5);
    Rooted<Item> namespace_root(roots, js_name_item(attribute->namespace_uri));
    Rooted<Item> local_root(roots, js_name_item(attribute->local_name));
    Rooted<Item> previous_root(roots, dom_core_get_attribute_node_ns(n, namespace_root.get(), local_root.get()));
    DomAttr* previous = dom_attribute_from_item(previous_root.get());
    if (previous == attribute) return attr_item;
    if (!dom_prepare_cross_document_insertion(attribute, element)) return ItemError;
    Rooted<Item> name_root(roots, js_name_item(attribute->qualified_name));
    Rooted<Item> value_root(roots, dom_attribute_data_item(attribute));
    // detach before writing so the replaced Attr keeps its original value and identity.
    if (previous) dom_attribute_node_detach(previous);
    dom_set_attribute_ns_value(n, namespace_root.get(), name_root.get(), value_root.get(),
        previous ? StrView{previous->value.get(), previous->value_length} : StrView{}, true);
    attribute->owner_changed = dom_attribute_node_owner_changed;
    dom_attribute_node_attach(element, attribute);
    return previous_root.get();
}

extern "C" Item dom_core_remove_attribute_node(Item n, Item attr_item) {
    DomElement* element = dom_op_element(n);
    DomAttr* attribute = dom_attribute_from_item(attr_item);
    if (!element || !attribute) return dom_raise_type_error("An Attr node is required");
    if (attribute->owner_element != element)
        return dom_raise_exception("NotFoundError", "The attribute does not belong to this element");
    RootFrame roots(2);
    Rooted<Item> name_root(roots, js_name_item(attribute->local_name));
    Rooted<Item> namespace_root(roots, js_name_item(attribute->namespace_uri));
    dom_core_remove_attribute_ns(n, namespace_root.get(), name_root.get());
    return attr_item;
}

static bool dom_attribute_name_valid(const char* name, size_t length, bool prefix) {
    if (!length) return false;
    for (size_t i = 0; i < length; i++) {
        char ch = name[i];
        if (!ch || dom_token_list_is_ascii_whitespace(ch) || ch == '/' || ch == '>' || (!prefix && ch == '=')) return false;
    }
    return true;
}

extern "C" Item dom_core_create_attribute(Item document_item, Item namespace_item, Item name, Item namespaced) {
    DomDocument* document = (DomDocument*)dom_document_from_item(document_item);
    if (!document) return dom_raise_type_error("A Document receiver is required");
    RootFrame roots(2);
    Rooted<Item> name_root(roots, name), namespace_root(roots, namespace_item);
    if (namespace_item.item != ITEM_NULL && !is_js_undefined(namespace_item)) {
        namespace_root.set(js_to_string(namespace_item));
        JS_RETURN_IF_ERROR(namespace_root.get());
    }
    name_root.set(js_to_string(name_root.get()));
    JS_RETURN_IF_ERROR(name_root.get());
    String* text = it2s(name_root.get());
    const char* uri = fn_to_cstr(namespace_root.get());
    if (!uri) uri = "";
    bool with_namespace = js_is_truthy(namespaced);
    const char* colon = with_namespace ? (const char*)memchr(text->chars, ':', text->len) : nullptr;
    size_t prefix_length = colon ? (size_t)(colon - text->chars) : 0;
    size_t local_start = colon ? prefix_length + 1 : 0;
    if ((colon && !dom_attribute_name_valid(text->chars, prefix_length, true)) ||
        !dom_attribute_name_valid(text->chars + local_start, text->len - local_start, false))
        return dom_raise_exception("InvalidCharacterError", "Invalid attribute name");
    if (with_namespace && ((colon && !*uri) ||
        (colon && prefix_length == 3 && !memcmp(text->chars, "xml", 3) && strcmp(uri, "http://www.w3.org/XML/1998/namespace")) ||
        (((colon && prefix_length == 5 && !memcmp(text->chars, "xmlns", 5)) || !strcmp(text->chars, "xmlns")) && strcmp(uri, "http://www.w3.org/2000/xmlns/")) ||
        (!strcmp(uri, "http://www.w3.org/2000/xmlns/") && strcmp(text->chars, "xmlns") &&
            !(colon && prefix_length == 5 && !memcmp(text->chars, "xmlns", 5)))))
        return dom_raise_exception("NamespaceError", "The attribute prefix and namespace do not match");
    DomAttr* attribute = dom_attribute_node_create(document, with_namespace ? uri : "", text->chars, "");
    if (!attribute) return ItemError;
    if (!with_namespace && !document->xml_document) {
        const char* fields[] = {attribute->qualified_name.get(), attribute->local_name.get()};
        for (const char* field : fields) {
            char* chars = const_cast<char*>(field);
            for (; *chars; chars++) if (*chars >= 'A' && *chars <= 'Z') *chars += 'a' - 'A';
        }
    }
    attribute->owner_changed = dom_attribute_node_owner_changed;
    return dom_wrap_element(attribute);
}

extern "C" Item dom_core_attribute_collection_owner(Item attributes) {
    if (get_type_id(attributes) != LMD_TYPE_VARRAY || !attributes.varray ||
        attributes.varray->vtable != &dom_child_collection_varray_vtable)
        return dom_raise_type_error("A NamedNodeMap receiver is required");
    DomCollectionVArray* collection = (DomCollectionVArray*)attributes.varray->data;
    return collection && collection->kind == DOM_VARRAY_ATTRIBUTES
        ? collection->owner : dom_raise_type_error("A NamedNodeMap receiver is required");
}

extern "C" Item dom_core_remove_named_attribute(Item n, Item ns, Item name, Item namespaced) {
    RootFrame roots(1);
    Rooted<Item> attribute(roots, js_is_truthy(namespaced)
        ? dom_core_get_attribute_node_ns(n, ns, name) : dom_core_get_attribute_node(n, name));
    JS_RETURN_IF_ERROR(attribute.get());
    if (attribute.get().item == ITEM_NULL)
        return dom_raise_exception("NotFoundError", "The named attribute does not exist");
    return dom_core_remove_attribute_node(n, attribute.get());
}

static Item dom_set_attribute_ns_value(Item n, Item ns, Item qname, Item value_arg,
        StrView replaced_value, bool replace_name) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    RootFrame roots(4);
    Rooted<Item> receiver(roots, n), uri(roots, ns), key(roots, qname), converted(roots, js_to_string(value_arg));
    JS_RETURN_IF_ERROR(converted.get());
    const char* namespace_uri = fn_to_cstr(uri.get());
    const char* qualified_name = fn_to_cstr(key.get());
    if (dom_identifier_has_nul(key.get()) || dom_identifier_has_nul(uri.get()))
        return dom_raise_exception("InvalidCharacterError", "Invalid attribute name or namespace");
    StrView value = dom_item_text_view(converted.get());
    if (!qualified_name || !value.str) return ItemNull;
    if (!namespace_uri) namespace_uri = "";
    const char* colon = *namespace_uri ? strchr(qualified_name, ':') : nullptr;
    const char* stored_name = dom_element_find_qualified_attribute(elem, namespace_uri, colon ? colon + 1 : qualified_name);
    // setAttributeNS preserves the existing Attr's prefix and identity for an expanded name.
    if (!stored_name || replace_name) stored_name = qualified_name;
    const char* local_name = colon ? colon + 1 : qualified_name;
    StrView previous = replaced_value;
    if (!previous.str)
        previous.str = dom_element_attribute_value_ns(elem, namespace_uri, local_name, &previous.length);
    // null-namespace writes can use the same metadata and paint paths as setAttribute.
    if (!*namespace_uri && !replace_name && !replaced_value.str &&
        dom_try_set_attribute_without_layout(elem, stored_name, value)) return ItemNull;
    DomAttributeOldValue old_value(previous);
    if (!dom_element_set_attribute_ns(elem, namespace_uri, stored_name, value, replace_name)) return ItemNull;
    if (!*namespace_uri) dom_attribute_value_did_set(elem, stored_name, value, old_value.view());
    else dom_notify_mutation_detail_n(DOM_JS_MUTATION_ATTRIBUTE, elem, elem->parent,
        stored_name, old_value.get(), old_value.view().length);
    return ItemNull;
}

extern "C" Item dom_core_set_attribute_ns(Item n, Item ns, Item qname, Item value_arg) {
    return dom_set_attribute_ns_value(n, ns, qname, value_arg, {});
}

extern "C" Item dom_core_remove_attribute_ns(Item n, Item ns, Item local) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    const char* namespace_uri = fn_to_cstr(ns);
    const char* local_name = fn_to_cstr(local);
    if (!local_name || dom_identifier_has_nul(local) || dom_identifier_has_nul(ns)) return ItemNull;
    if (!namespace_uri) namespace_uri = "";
    const char* name = dom_element_find_qualified_attribute(elem, namespace_uri, local_name);
    StrView old_value = {};
    old_value.str = dom_element_attribute_value_ns(elem, namespace_uri, local_name, &old_value.length);
    DomAttributeOldValue saved(old_value);
    if (name && dom_element_remove_attribute_ns(elem, namespace_uri, local_name)) {
        if (!*namespace_uri) dom_clear_direct_element_ref(elem, name);
        dom_notify_mutation_detail_n(DOM_JS_MUTATION_ATTRIBUTE, elem, elem->parent,
            name, saved.get(), saved.view().length);
    }
    return ItemNull;
}

static DomElement* dom_html_element_receiver(Item receiver) {
    DomElement* element = dom_is_element(receiver) ? dom_op_element(receiver) : nullptr;
    return element && strcmp(dom_element_namespace_uri(element), "http://www.w3.org/1999/xhtml") == 0
        ? element : nullptr;
}

static Item dom_html_hidden_get(Item, Item receiver, Item*, int, uint64_t*) {
    DomElement* element = dom_html_element_receiver(receiver);
    if (!element) return dom_raise_type_error("HTMLElement receiver required");
    const char* value = dom_element_attribute_value_ns(element, "", "hidden");
    if (value && str_ieq_cstr(value, "until-found")) return js_name_item("until-found");
    return (Item){.item = b2it(value != nullptr)};
}

static Item dom_html_hidden_set(Item, Item receiver, Item* args, int count, uint64_t*) {
    RootFrame roots(4);
    Rooted<Item> target(roots, receiver), value(roots, count ? args[0] : ItemNull);
    Rooted<Item> name(roots, ItemNull), attribute(roots, ItemNull);
    if (!dom_html_element_receiver(target.get())) return dom_raise_type_error("HTMLElement receiver required");
    TypeId type = get_type_id(value.get());
    bool until_found = false;
    if (type != LMD_TYPE_BOOL && type != LMD_TYPE_INT && type != LMD_TYPE_FLOAT &&
        type != LMD_TYPE_NULL && type != LMD_TYPE_UNDEFINED) {
        // Other values go through the DOMString branch of the WebIDL union.
        value.set(js_to_string(value.get()));
        if (item_is_error(value.get())) return value.get();
        const String* text = value.get().get_string();
        until_found = text && text->len == sizeof("until-found") - 1 &&
            str_ieq_cstr(text->chars, "until-found");
    }
    name.set(js_name_item("hidden"));
    if (js_is_truthy(value.get())) {
        attribute.set(js_name_item(until_found ? "until-found" : ""));
        return dom_core_set_attribute_ns(target.get(), ItemNull, name.get(), attribute.get());
    }
    return dom_core_remove_attribute_ns(target.get(), ItemNull, name.get());
}

static void dom_install_html_accessor(Item prototype, const char* property,
                                       JsNativeCallBody read, JsNativeCallBody write,
                                       uint64_t payload = 0) {
    RootFrame roots(4);
    Rooted<Item> owner(roots, prototype), name(roots, js_name_item(property));
    Rooted<Item> getter(roots, js_new_native_payload_function(read, payload, 0));
    Rooted<Item> setter(roots, js_new_native_payload_function(write, payload, 1));
    dom_realm_install_accessor(owner.get(), name.get(), getter.get(), setter.get(), 0);
}

static Item dom_html_resource_handler_get(Item callee, Item receiver, Item*, int, uint64_t*) {
    DomElement* element = dom_html_element_receiver(receiver);
    if (!element) return dom_raise_type_error("HTMLElement receiver required");
    const char* name = html_resource_event_properties[js_fn_native((JsFunction*)callee.function)->target.bits];
    return dom_event_handler_for_node(element, name + 2);
}

static Item dom_html_resource_handler_set(Item callee, Item receiver, Item* args, int count, uint64_t*) {
    DomElement* element = dom_html_element_receiver(receiver);
    if (!element) return dom_raise_type_error("HTMLElement receiver required");
    const char* name = html_resource_event_properties[js_fn_native((JsFunction*)callee.function)->target.bits];
    dom_event_handler_property_set_for_node(element, name, (int)strlen(name), count ? args[0] : ItemNull);
    return make_js_undefined();
}

void dom_install_html_resource_handlers(Item prototype) {
    RootFrame roots(1);
    Rooted<Item> owner(roots, prototype);
    for (size_t i = 0; i < sizeof(html_resource_event_properties) / sizeof(*html_resource_event_properties); i++) {
        dom_install_html_accessor(owner.get(), html_resource_event_properties[i],
            dom_html_resource_handler_get, dom_html_resource_handler_set, i);
    }
}

static const char* const html_script_properties[] = {"type", "async", "defer"};

static Item dom_html_script_property_get(Item callee, Item receiver, Item*, int, uint64_t*) {
    if (!dom_element_is_html_tag(dom_html_element_receiver(receiver), MARKUP_NAME_SCRIPT))
        return dom_raise_type_error("HTMLScriptElement receiver required");
    const char* name = html_script_properties[js_fn_native((JsFunction*)callee.function)->target.bits];
    return dom_get_property_impl(receiver, js_name_item(name));
}

static Item dom_html_script_property_set(Item callee, Item receiver, Item* args, int count, uint64_t*) {
    if (!dom_element_is_html_tag(dom_html_element_receiver(receiver), MARKUP_NAME_SCRIPT))
        return dom_raise_type_error("HTMLScriptElement receiver required");
    const char* name = html_script_properties[js_fn_native((JsFunction*)callee.function)->target.bits];
    // use the existing reflection path so a captured async setter also clears force-async.
    JS_RETURN_IF_ERROR(dom_set_property_impl(receiver, js_name_item(name), count ? args[0] : make_js_undefined()));
    return make_js_undefined();
}

void dom_install_html_script_properties(Item prototype) {
    RootFrame roots(1);
    Rooted<Item> owner(roots, prototype);
    for (size_t i = 0; i < sizeof(html_script_properties) / sizeof(*html_script_properties); i++) {
        dom_install_html_accessor(owner.get(), html_script_properties[i],
            dom_html_script_property_get, dom_html_script_property_set, i);
    }
}

void dom_install_html_hidden(Item prototype) {
    dom_install_html_accessor(prototype, "hidden", dom_html_hidden_get, dom_html_hidden_set);
}

static Item dom_html_inert_get(Item, Item receiver, Item*, int, uint64_t*) {
    DomElement* element = dom_html_element_receiver(receiver);
    if (!element) return dom_raise_type_error("HTMLElement receiver required");
    return (Item){.item = b2it(element->has_attribute("inert"))};
}

static Item dom_html_inert_set(Item, Item receiver, Item* args, int count, uint64_t*) {
    RootFrame roots(2);
    Rooted<Item> target(roots, receiver), name(roots, js_name_item("inert"));
    if (!dom_html_element_receiver(target.get())) return dom_raise_type_error("HTMLElement receiver required");
    return count && js_is_truthy(args[0])
        ? dom_core_set_attribute_ns(target.get(), ItemNull, name.get(), js_name_item(""))
        : dom_core_remove_attribute_ns(target.get(), ItemNull, name.get());
}

void dom_install_html_inert(Item prototype) {
    dom_install_html_accessor(prototype, "inert", dom_html_inert_get, dom_html_inert_set);
}

static Item dom_html_popover_get(Item, Item receiver, Item*, int, uint64_t*) {
    DomElement* element = dom_html_element_receiver(receiver);
    if (!element) return dom_raise_type_error("HTMLElement receiver required");
    const char* value = dom_element_attribute_value_ns(element, "", "popover");
    switch (dom_popover_mode(value)) {
        case DOM_POPOVER_AUTO: return js_name_item("auto");
        case DOM_POPOVER_HINT: return js_name_item("hint");
        case DOM_POPOVER_MANUAL: return js_name_item("manual");
        default: return ItemNull;
    }
}

static Item dom_html_popover_set(Item, Item receiver, Item* args, int count, uint64_t*) {
    RootFrame roots(3);
    Rooted<Item> target(roots, receiver), value(roots, count ? args[0] : ItemNull);
    Rooted<Item> name(roots, js_name_item("popover"));
    if (!dom_html_element_receiver(target.get())) return dom_raise_type_error("HTMLElement receiver required");
    if (get_type_id(value.get()) == LMD_TYPE_NULL || is_js_undefined(value.get()))
        return dom_core_remove_attribute_ns(target.get(), ItemNull, name.get());
    value.set(js_to_string(value.get()));
    JS_RETURN_IF_ERROR(value.get());
    return dom_core_set_attribute_ns(target.get(), ItemNull, name.get(), value.get());
}

void dom_install_html_popover(Item prototype) {
    dom_install_html_accessor(prototype, "popover", dom_html_popover_get, dom_html_popover_set);
}

static DomElement* dom_html_button_receiver(Item receiver) {
    DomElement* element = dom_html_element_receiver(receiver);
    return dom_element_is_html_tag(element, MARKUP_NAME_BUTTON) ? element : nullptr;
}

static Item dom_html_command_get(Item, Item receiver, Item*, int, uint64_t*) {
    DomElement* button = dom_html_button_receiver(receiver);
    if (!button) return dom_raise_type_error("HTMLButtonElement receiver required");
    const char* raw = dom_element_attribute_value_ns(button, "", "command");
    DomButtonCommand command = dom_button_command(raw);
    return js_name_item(command == DOM_COMMAND_CUSTOM ? raw : k_button_commands[command]);
}

static Item dom_html_button_set_string(Item receiver, Item value_arg, const char* attribute) {
    RootFrame roots(2);
    Rooted<Item> target(roots, receiver), value(roots, value_arg);
    if (!dom_html_button_receiver(target.get())) return dom_raise_type_error("HTMLButtonElement receiver required");
    value.set(js_to_string(value.get()));
    JS_RETURN_IF_ERROR(value.get());
    return dom_core_set_attribute_ns(target.get(), ItemNull, js_name_item(attribute), value.get());
}

static Item dom_html_command_set(Item, Item receiver, Item* args, int count, uint64_t*) {
    return dom_html_button_set_string(receiver, count ? args[0] : make_js_undefined(), "command");
}

static Item dom_html_button_type_get(Item, Item receiver, Item*, int, uint64_t*) {
    DomElement* button = dom_html_button_receiver(receiver);
    if (!button) return dom_raise_type_error("HTMLButtonElement receiver required");
    return js_name_item(radiant_form_button_type(button));
}

static Item dom_html_button_type_set(Item, Item receiver, Item* args, int count, uint64_t*) {
    return dom_html_button_set_string(receiver, count ? args[0] : make_js_undefined(), "type");
}

static Item dom_html_command_for_get(Item, Item receiver, Item*, int, uint64_t*) {
    DomElement* button = dom_html_button_receiver(receiver);
    if (!button) return dom_raise_type_error("HTMLButtonElement receiver required");
    DomElement* target = dom_button_command_target(button);
    return target ? dom_wrap_element(target) : ItemNull;
}

static Item dom_html_command_for_set(Item, Item receiver, Item* args, int count, uint64_t*) {
    DomElement* button = dom_html_button_receiver(receiver);
    if (!button) return dom_raise_type_error("HTMLButtonElement receiver required");
    return dom_element_ref_set(button, &k_command_for, count ? args[0] : ItemNull);
}

void dom_install_html_button_properties(Item prototype) {
    dom_install_html_accessor(prototype, "type", dom_html_button_type_get, dom_html_button_type_set);
    dom_install_html_accessor(prototype, "command", dom_html_command_get, dom_html_command_set);
    dom_install_html_accessor(prototype, "commandForElement", dom_html_command_for_get, dom_html_command_for_set);
}

static constexpr struct {
    const char* property;
    const char* attribute;
    const char* first_value;
    const char* second_value;
    const char* default_value;
} k_template_shadow_attrs[] = {
    {"shadowRootMode", "shadowrootmode", "open", "closed", ""},
    {"shadowRootDelegatesFocus", "shadowrootdelegatesfocus", nullptr, nullptr, nullptr},
    {"shadowRootClonable", "shadowrootclonable", nullptr, nullptr, nullptr},
    {"shadowRootSerializable", "shadowrootserializable", nullptr, nullptr, nullptr},
    {"shadowRootSlotAssignment", "shadowrootslotassignment", "named", "manual", "named"},
};

static Item dom_template_shadow_get(Item callee, Item receiver, Item*, int, uint64_t*) {
    auto& entry = k_template_shadow_attrs[js_fn_native((JsFunction*)callee.function)->target.bits];
    DomElement* element = dom_html_element_receiver(receiver);
    if (!dom_element_is_html_tag(element, MARKUP_NAME_TEMPLATE))
        return dom_raise_type_error("HTMLTemplateElement receiver required");
    const char* raw = dom_element_attribute_value_ns(element, "", entry.attribute);
    if (!entry.first_value) return (Item){.item = b2it(raw != nullptr)};
    if (raw && str_ieq_cstr(raw, entry.first_value)) return js_name_item(entry.first_value);
    if (raw && str_ieq_cstr(raw, entry.second_value)) return js_name_item(entry.second_value);
    return js_name_item(entry.default_value);
}

static Item dom_template_shadow_set(Item callee, Item receiver, Item* args, int count, uint64_t*) {
    auto& entry = k_template_shadow_attrs[js_fn_native((JsFunction*)callee.function)->target.bits];
    JS_ROOTS(roots, owner, receiver, value, count ? args[0] : make_js_undefined(),
        attribute, js_name_item(entry.attribute));
    if (!dom_element_is_html_tag(dom_html_element_receiver(owner.get()), MARKUP_NAME_TEMPLATE))
        return dom_raise_type_error("HTMLTemplateElement receiver required");
    if (!entry.first_value && !js_is_truthy(value.get()))
        return dom_core_remove_attribute_ns(owner.get(), ItemNull, attribute.get());
    value.set(entry.first_value ? js_to_string(value.get()) : js_name_item(""));
    JS_RETURN_IF_ERROR(value.get());
    return dom_core_set_attribute_ns(owner.get(), ItemNull, attribute.get(), value.get());
}

void dom_install_html_template_properties(Item prototype) {
    RootFrame roots(1);
    Rooted<Item> owner(roots, prototype);
    for (size_t i = 0; i < sizeof(k_template_shadow_attrs) / sizeof(*k_template_shadow_attrs); i++)
        dom_install_html_accessor(owner.get(), k_template_shadow_attrs[i].property,
            dom_template_shadow_get, dom_template_shadow_set, i);
}

extern "C" Item dom_core_has_attribute(Item n, Item name) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return (Item){.item = ITEM_FALSE};
    const char* attr_name = fn_to_cstr(name);
    if (!attr_name) return (Item){.item = ITEM_FALSE};
    if (dom_is_internal_attr(attr_name)) return (Item){.item = ITEM_FALSE};
    bool has = elem->has_attribute(attr_name);
    return (Item){.item = b2it(has ? 1 : 0)};
}

extern "C" Item dom_core_toggle_attribute(Item n, Item name, Item force) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return (Item){.item = ITEM_FALSE};
    const char* attr_name = fn_to_cstr(name);
    if (!attr_name) return (Item){.item = ITEM_FALSE};

    bool has = elem->has_attribute(attr_name);
    const char* old_value = has ? elem->get_attribute(attr_name) : nullptr;
    // An absent `force` toggles; a supplied falsy one removes. The two are not
    // the same, so absence arrives as undefined rather than as a falsy value.
    bool should_have = get_type_id(force) == LMD_TYPE_UNDEFINED
        ? !has : js_is_truthy(force);

    if (should_have && !has) {
        elem->set_attribute(attr_name, "");
    } else if (!should_have && has) {
        elem->remove_attribute(attr_name);
        if (_is_tag(elem, "select") && str_icmp_cstr(attr_name, "multiple") == 0) {
            _select_ask_for_reset(elem);
        }
    }
    if (should_have != has) {
        dom_clear_direct_element_ref(elem, attr_name);
        // MutationObserver filters depend on toggleAttribute preserving the
        // changed name; a null name turns self-filtered updates into feedback loops.
        dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, (DomNode*)elem,
                               elem->parent, attr_name, old_value);
    }
    return (Item){.item = b2it(should_have ? 1 : 0)};
}

// ---------------------------------------------------------------------------
// SVG, text-control, popover and collection rows. Each was an arm whose guard
// (SVG-ness, text-control-ness) is part of the operation, so the guard moves
// into the row and the arm becomes a delegation.
// ---------------------------------------------------------------------------

static DomElement* dom_op_svg_element(Item n) {
    DomElement* elem = dom_op_element(n);
    return elem && dom_element_is_svg(elem) ? elem : nullptr;
}

static DomElement* dom_op_text_control(Item n) {
    DomElement* elem = dom_op_element(n);
    return elem && tc_is_text_control_elem(elem) ? elem : nullptr;
}

extern "C" Item dom_core_svg_create_matrix(Item n) {
    return dom_op_svg_element(n) ? dom_svg_create_matrix() : ItemNull;
}
extern "C" Item dom_core_svg_create_point(Item n) {
    return dom_op_svg_element(n) ? dom_svg_create_point() : ItemNull;
}
extern "C" Item dom_core_svg_create_transform(Item n) {
    return dom_op_svg_element(n) ? dom_svg_create_transform() : ItemNull;
}
extern "C" Item dom_core_svg_create_transform_from_matrix(Item n, Item matrix) {
    return dom_op_svg_element(n) ? dom_svg_create_transform_from_matrix(matrix) : ItemNull;
}
extern "C" Item dom_core_svg_bbox(Item n) {
    DomElement* elem = dom_op_svg_element(n);
    return elem ? dom_svg_get_bbox_for_element(elem) : ItemNull;
}
extern "C" Item dom_core_svg_ctm(Item n) {
    DomElement* elem = dom_op_svg_element(n);
    return elem ? dom_svg_make_matrix(dom_svg_ctm(elem, false)) : ItemNull;
}
extern "C" Item dom_core_svg_screen_ctm(Item n) {
    DomElement* elem = dom_op_svg_element(n);
    return elem ? dom_svg_make_matrix(dom_svg_ctm(elem, true)) : ItemNull;
}

extern "C" Item dom_core_text_control_select(Item n) {
    DomElement* elem = dom_op_text_control(n);
    return elem ? dom_text_control_select_bridge((void*)elem) : ItemNull;
}
extern "C" Item dom_core_text_control_caret_bounds(Item n) {
    DomElement* elem = dom_op_text_control(n);
    return elem ? dom_text_control_caret_bounds(elem) : ItemNull;
}
extern "C" Item dom_core_text_control_boundary_from_point(Item n, Item x, Item y) {
    DomElement* elem = dom_op_text_control(n);
    return elem ? dom_text_control_boundary_from_point(elem, x, y) : ItemNull;
}
extern "C" Item dom_core_boundary_from_point(Item n, Item x, Item y, Item behavior) {
    DomElement* elem = dom_op_element(n);
    return elem ? dom_boundary_from_point(elem, x, y, behavior) : ItemNull;
}

extern "C" Item dom_core_show_popover(Item n) {
    return dom_core_show_popover_options(n, make_js_undefined());
}

static Item dom_popover_source_option(Item options) {
    if (!js_is_object_value(options)) return ItemNull;
    JS_ASSIGN_OR_RETURN(source, dom_realm_get_cstr(options, "source"));
    if (is_js_undefined(source)) return ItemNull;
    if (!dom_html_element_receiver(source))
        return dom_raise_type_error("Popover source must be an HTMLElement");
    return source;
}

extern "C" Item dom_core_show_popover_options(Item n, Item options) {
    RootFrame roots(2);
    Rooted<Item> target(roots, n);
    DomElement* elem = dom_html_element_receiver(target.get());
    if (!elem) return dom_raise_type_error("HTMLElement receiver required");
    if (get_type_id(options) != LMD_TYPE_NULL && !is_js_undefined(options) &&
        !js_is_object_value(options)) return dom_raise_type_error("Invalid ShowPopoverOptions");
    Rooted<Item> source(roots, dom_popover_source_option(options));
    JS_RETURN_IF_ERROR(source.get());
    JS_RETURN_IF_ERROR(dom_show_popover(elem, dom_html_element_receiver(source.get()), dom_realm_active()));
    return make_js_undefined();
}

extern "C" Item dom_core_hide_popover(Item n) {
    RootFrame roots(1);
    Rooted<Item> target(roots, n);
    DomElement* elem = dom_html_element_receiver(target.get());
    if (!elem) return dom_raise_type_error("HTMLElement receiver required");
    unsigned flags = DOM_POPOVER_CLOSE_EVENTS | DOM_POPOVER_CLOSE_RESTORE_FOCUS;
    if (dom_realm_active()) flags |= DOM_POPOVER_CLOSE_THROW;
    JS_RETURN_IF_ERROR(dom_hide_popover(elem, nullptr, flags));
    return make_js_undefined();
}

extern "C" Item dom_core_toggle_popover(Item n, Item options) {
    RootFrame roots(3);
    Rooted<Item> target(roots, n), init(roots, options);
    DomElement* elem = dom_html_element_receiver(target.get());
    if (!elem) return dom_raise_type_error("HTMLElement receiver required");
    Rooted<Item> source(roots, dom_popover_source_option(init.get()));
    JS_RETURN_IF_ERROR(source.get());
    bool dictionary = js_is_object_value(init.get());
    Item force = dictionary ? dom_realm_get_cstr(init.get(), "force") : init.get();
    JS_RETURN_IF_ERROR(force);
    bool open = elem->is_popover_open();
    bool unspecified = is_js_undefined(force) || (!dictionary && get_type_id(force) == LMD_TYPE_NULL);
    bool desired = unspecified ? !open : js_is_truthy(force);
    // An explicit force equal to current visibility still validates the element.
    if (open == desired) {
        JS_RETURN_IF_ERROR(dom_check_popover_validity(elem, open, nullptr, dom_realm_active()));
    } else if (desired) {
        JS_RETURN_IF_ERROR(dom_show_popover(elem, dom_html_element_receiver(source.get()), dom_realm_active()));
    } else {
        JS_RETURN_IF_ERROR(dom_core_hide_popover(target.get()));
    }
    return (Item){.item = b2it(elem->is_popover_open())};
}

extern "C" Item dom_core_elements_by_tag_name(Item n, Item name) {
    DomElement* elem = dom_op_element(n);
    return elem ? dom_live_element_get_elements_by_tag_name_bridge((void*)elem, name) : ItemNull;
}
extern "C" Item dom_core_elements_by_class_name(Item n, Item name) {
    DomElement* elem = dom_op_element(n);
    return elem ? dom_live_element_get_elements_by_class_name_bridge((void*)elem, name) : ItemNull;
}
extern "C" Item dom_core_insert_adjacent_element(Item n, Item where, Item node) {
    DomElement* elem = dom_op_element(n);
    return elem ? dom_insert_adjacent_element_bridge((void*)elem, where, node) : ItemNull;
}
extern "C" Item dom_core_insert_adjacent_html(Item n, Item where, Item html) {
    DomElement* elem = dom_op_element(n);
    return elem ? dom_insert_adjacent_html_bridge((void*)elem, where, html) : ItemNull;
}
extern "C" Item dom_core_insert_adjacent_text(Item n, Item where, Item text) {
    DomElement* elem = dom_op_element(n);
    return dom_insert_adjacent_text_bridge(elem, where, text);
}

// ---------------------------------------------------------------------------
// The last executor arms that still carried a body. Each is now a named row;
// the arm becomes a delegation. Receiver guards that are part of the operation
// (text-control-ness, `<select>`-ness, `<dialog>`-ness) move into the row, so
// both doors apply the same guard rather than each door applying its own.
// ---------------------------------------------------------------------------

static Item dom_shadow_root_wrapper(DomElement* host, DomElement* shadow) {
    if (!dom_ensure_roots()) return ItemError;
    NameRef& name = js_runtime_state.dom.shadow_root_private_name;
    if (!name) name = name_pool_create_unique_private(context->name_pool, {"#ShadowRoot", 11});
    if (!name) return ItemError;
    Item key = {.item = s2it(name)};
    Item retained = ItemNull;
    if (expando_get_property(host, key, &retained) && dom_unwrap_element(retained) == shadow)
        return retained;

    RootFrame roots(2);
    Rooted<Item> wrapper(roots, dom_wrap_element(shadow));
    Rooted<Item> state(roots, expando_get_or_create_map(host));
    if (wrapper.get().item == ITEM_NULL || state.get().item == ITEM_NULL) return ItemError;
    // The native host owns the attached root. Keep its wrapper reachable from
    // the host's traced state so WeakMap keys survive wrapper-cache collection.
    Item stored = expando_map_has_key(state.get(), key)
        ? js_private_property_set(state.get(), key, wrapper.get(), 1)
        : js_private_field_define(state.get(), key, wrapper.get());
    JS_RETURN_IF_ERROR(stored);
    return wrapper.get();
}

// The fragment owns the shadow DOM without changing its source parentage.
extern "C" Item dom_core_attach_shadow(Item n, Item init) {
    RootFrame roots(3);
    Rooted<Item> receiver_root(roots, n), init_root(roots, init), option(roots, ItemNull);
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    Item clonable = dom_optional_dictionary_boolean(init_root.get(), "clonable");
    if (item_is_error(clonable)) return clonable;
    Item delegates_focus = dom_optional_dictionary_boolean(init_root.get(), "delegatesFocus");
    if (item_is_error(delegates_focus)) return delegates_focus;
    option.set(dom_realm_get_cstr(init_root.get(), "mode"));
    if (item_is_error(option.get())) return option.get();
    option.set(js_to_string(option.get()));
    if (item_is_error(option.get())) return option.get();
    const char* mode = fn_to_cstr(option.get());
    bool closed = mode && strcmp(mode, "closed") == 0;
    if (!closed && (!mode || strcmp(mode, "open") != 0))
        return dom_raise_type_error("ShadowRoot mode must be open or closed");
    Item serializable = dom_optional_dictionary_boolean(init_root.get(), "serializable");
    if (item_is_error(serializable)) return serializable;
    option.set(dom_realm_get_cstr(init_root.get(), "slotAssignment"));
    if (item_is_error(option.get())) return option.get();
    bool manual = false;
    if (!is_js_undefined(option.get())) {
        option.set(js_to_string(option.get()));
        if (item_is_error(option.get())) return option.get();
        const char* assignment = fn_to_cstr(option.get());
        manual = assignment && strcmp(assignment, "manual") == 0;
        if (!manual && (!assignment || strcmp(assignment, "named") != 0))
            return dom_raise_type_error("ShadowRoot slotAssignment must be named or manual");
    }
    if (strcmp(dom_element_namespace_uri(elem), "http://www.w3.org/1999/xhtml") ||
        !dom_html_shadow_host_name(elem->local_name()))
        return dom_raise_exception("NotSupportedError", "Invalid shadow host");
    if (DomElement* existing = elem->shadow_root_element()) {
        ShadowStyle* state = existing->shadow_style();
        if (!state || !state->declarative || state->closed != closed)
            return dom_raise_exception("NotSupportedError", "Element already has a shadow root");
        // hydration retains root identity and options while removing its parsed children.
        option.set(dom_shadow_root_wrapper(elem, existing));
        JS_RETURN_IF_ERROR(option.get());
        state->declarative = false;
        if (!dom_replace_inner_html(existing, strview_init("", 0), true)) return ItemError;
        return option.get();
    }
    DomElement* frag = dom_attach_shadow_root(elem, {
        closed, js_is_truthy(delegates_focus), manual, js_is_truthy(clonable), js_is_truthy(serializable), false,
    });
    if (!frag) return ItemError;

    // Attaching even an empty shadow root replaces the rendered light children.
    dom_mutation_notify(DOM_JS_MUTATION_STYLE, elem, elem->parent);
    return dom_shadow_root_wrapper(elem, frag);
}

Item dom_read_shadow_property(Item receiver, DomShadowProperty property) {
    DomNode* node = (DomNode*)dom_unwrap_element(receiver);
    DomElement* element = node ? node->as_element() : nullptr;
    if (property == DomShadowProperty::root) {
        if (!element || !dom_is_element(receiver)) return dom_raise_type_error("Element receiver required");
        DomElement* shadow = element->shadow_root_element();
        return shadow && !shadow->is_closed_shadow_root()
            ? dom_shadow_root_wrapper(element, shadow) : ItemNull;
    }
    if (property == DomShadowProperty::assigned_element_slot || property == DomShadowProperty::assigned_text_slot) {
        bool text_receiver = property == DomShadowProperty::assigned_text_slot;
        if (text_receiver ? !node || !node->is_text() : !element || !dom_is_element(receiver))
            return dom_raise_type_error(text_receiver ? "Text receiver required" : "Element receiver required");
        DomElement* slot = dom_find_assigned_slot(node);
        DomElement* shadow = dom_shadow_root(slot);
        return shadow && !shadow->is_closed_shadow_root() ? dom_wrap_element(slot) : ItemNull;
    }
    const ShadowStyle* state = element ? element->shadow_style() : nullptr;
    DomElement* host = state ? state->host.get() : nullptr;
    if (!host) return dom_raise_type_error("ShadowRoot receiver required");
    if (property == DomShadowProperty::host) return dom_wrap_element(host);
    if (property == DomShadowProperty::mode) return js_name_item(state->closed ? "closed" : "open");
    if (property == DomShadowProperty::style_sheets) return dom_cssom_get_shadow_stylesheets(receiver);
    if (property == DomShadowProperty::active_element) {
        DomElement* focused = dom_active_focus_target(element->doc);
        DomNode* adjusted = dom_retarget_node(focused, dom_shadow_root(focused), element);
        return adjusted && dom_shadow_root(adjusted) == element ? dom_wrap_element(adjusted) : ItemNull;
    }
    if (property == DomShadowProperty::slot_assignment)
        return js_name_item(state->manual_slot_assignment ? "manual" : "named");
    if (property == DomShadowProperty::clonable) return (Item){.item = b2it(state->clonable)};
    if (property == DomShadowProperty::serializable) return (Item){.item = b2it(state->serializable)};
    return (Item){.item = b2it(state->delegates_focus)};
}

static Item dom_collect_slot_nodes(DomElement* slot, bool flatten, bool elements_only, Item result) {
    DomSlotAssignment assignment = dom_slot_assignment(slot);
    DomNode* child = dom_slot_assigned_adjacent(assignment);
    bool fallback = !child && flatten;
    if (fallback) child = dom_source_child(slot, true);
    RootFrame roots(1);
    Rooted<Item> entry(roots, ItemNull);
    for (; child; child = fallback ? dom_source_sibling(child, true)
                                  : dom_slot_assigned_adjacent(assignment, child)) {
        if (fallback && !dom_node_is_slottable(child)) continue;
        DomElement* element = child->as_element();
        if (flatten && dom_element_is_html_tag(element, MARKUP_NAME_SLOT) && dom_shadow_root(child)) {
            JS_RETURN_IF_ERROR(dom_collect_slot_nodes(element, true, elements_only, result));
        } else if (!elements_only || element) {
            entry.set(dom_wrap_element(child));
            JS_RETURN_IF_ERROR(js_array_push(result, entry.get()));
        }
    }
    return result;
}

Item dom_slot_assigned_nodes(Item receiver, Item options, bool elements_only) {
    RootFrame roots(3);
    Rooted<Item> node(roots, receiver), dictionary(roots, options), result(roots, ItemNull);
    DomElement* slot = dom_op_element(node.get());
    if (!dom_element_is_html_tag(slot, MARKUP_NAME_SLOT))
        return dom_raise_type_error("HTMLSlotElement receiver required");
    Item flatten = dom_optional_dictionary_boolean(dictionary.get(), "flatten");
    if (item_is_error(flatten)) return flatten;
    result.set(js_array_new(0));
    if (!dom_shadow_root(slot)) return result.get();
    return dom_collect_slot_nodes(slot, js_is_truthy(flatten), elements_only, result.get());
}

Item dom_slot_assign(Item receiver, const Item* args, int count) {
    RootFrame roots(3);
    Rooted<Item> target(roots, receiver), trees(roots, ItemNull), tree(roots, ItemNull);
    DomElement* slot = dom_op_element(target.get());
    if (!dom_element_is_html_tag(slot, MARKUP_NAME_SLOT))
        return dom_raise_type_error("HTMLSlotElement receiver required");
    DomManualSlotInput* inputs = count
        ? (DomManualSlotInput*)mem_alloc(sizeof(DomManualSlotInput) * count, MEM_CAT_TEMP) : nullptr;
    if (count && !inputs) return ItemError;
    for (int i = 0; i < count; i++) {
        DomNode* node = (DomNode*)dom_unwrap_element(args[i]);
        // Fragment and document shells also use native DomElement storage.
        if (!dom_node_is_slottable(node) || (!node->is_text() && !dom_is_element(args[i]))) {
            mem_free(inputs);
            return dom_raise_type_error("assign arguments must be Element or Text nodes");
        }
        inputs[i] = {dom_node_ancestor_document(node), node};
    }
    ArrayList* affected = arraylist_new(count + 1);
    bool ok = affected && dom_slot_set_manual_assignment(slot, inputs, count, affected);
    mem_free(inputs);
    if (!ok) {
        arraylist_free(affected);
        return ItemError;
    }
    // Retain both sides of the distribution while reconciliation can enter the realm.
    trees.set(js_array_new(0));
    for (int i = 0; i < affected->length; i++) {
        tree.set(dom_wrap_element(affected->data[i]));
        js_array_push(trees.get(), tree.get());
    }
    for (int i = 0; i < affected->length; i++) {
        DomElement* root = (DomElement*)affected->data[i];
        if (dom_update_slots_in_tree(root)) {
            DomElement* host = root->shadow_host_element();
            dom_mutation_notify(DOM_JS_MUTATION_SLOT_DISTRIBUTION, host, host->parent);
        }
    }
    arraylist_free(affected);
    return make_js_undefined();
}

// compareDocumentPosition(other) -> bitmask per DOM §4.4. This was implemented
// twice -- once here and once as a private walker in the radiant module -- so
// the two doors each carried their own copy of the same tree comparison.
extern "C" Item dom_core_compare_document_position(Item n, Item other_item) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node) return (Item){.item = i2it(0)};
    DomNode* other = (DomNode*)dom_unwrap_element(other_item);
    if (!other) return (Item){.item = i2it(1)}; // disconnected
    if (node == other) return (Item){.item = i2it(0)};
    // node contains other -> CONTAINED_BY | FOLLOWING
    for (DomNode* p = other->parent; p; p = p->parent) {
        if (p == node) return (Item){.item = i2it(16 + 4)};
    }
    // other contains node -> CONTAINS | PRECEDING
    for (DomNode* p = node->parent; p; p = p->parent) {
        if (p == other) return (Item){.item = i2it(8 + 2)};
    }
    DomNode* a_path[256]; int a_depth = 0;
    for (DomNode* p = node; p && a_depth < 256; p = p->parent) a_path[a_depth++] = p;
    DomNode* b_path[256]; int b_depth = 0;
    for (DomNode* p = other; p && b_depth < 256; p = p->parent) b_path[b_depth++] = p;
    // different roots means the two nodes are in different trees
    if (a_depth == 0 || b_depth == 0 || a_path[a_depth-1] != b_path[b_depth-1]) {
        return (Item){.item = i2it(1)};
    }
    // descend to the deepest shared ancestor; the children below it are siblings
    int ai = a_depth - 1, bi = b_depth - 1;
    while (ai > 0 && bi > 0 && a_path[ai-1] == b_path[bi-1]) { ai--; bi--; }
    DomNode* a_child = (ai > 0) ? a_path[ai-1] : node;
    DomNode* b_child = (bi > 0) ? b_path[bi-1] : other;
    for (DomNode* s = a_child->next_sibling; s; s = s->next_sibling) {
        if (s == b_child) return (Item){.item = i2it(4)}; // other follows
    }
    return (Item){.item = i2it(2)}; // other precedes
}

static Item dom_open_dialog(Item n, bool modal, Item invoker = ItemNull) {
    RootFrame roots(2);
    Rooted<Item> target(roots, n), source(roots, invoker);
    DomElement* elem = dom_op_element(target.get());
    if (!dom_element_is_html_tag(elem, MARKUP_NAME_DIALOG))
        return dom_raise_type_error("HTMLDialogElement receiver required");
    if (elem->has_attribute("open")) {
        if (elem->is_dialog_modal() == modal) return make_js_undefined();
        return dom_raise_exception("InvalidStateError", "Dialog is already open in a different mode");
    }
    if (modal && (!dom_node_is_connected(elem) || elem->is_popover_open() ||
        !dom_doc_has_browsing_context(elem->doc)))
        return dom_raise_exception("InvalidStateError", "Dialog cannot enter modal state");
    Item allowed = dom_dispatch_before_toggle(target.get(), source.get(), true);
    JS_RETURN_IF_ERROR(allowed);
    // The listener may have opened it, removed it, or shown it as a popover.
    if (allowed.item == ITEM_FALSE || elem->has_attribute("open") ||
        (modal && (!dom_node_is_connected(elem) || elem->is_popover_open() ||
            !dom_doc_has_browsing_context(elem->doc))))
        return make_js_undefined();
    DomElement* invoker_element = dom_op_element(source.get());
    if (modal && !dom_top_layer_add(elem, invoker_element)) return ItemError;
    if (!elem->set_attribute("open", "")) {
        if (modal) dom_top_layer_remove(elem);
        return ItemError;
    }
    elem->set_dialog_modal(modal);
    if (elem->rare_ext) elem->rare_ext->dialog_previous_focus = dom_node_ref(dom_document_focused_target(elem->doc));
    // drop a newly inert focus before recording reflow or dispatching popup events.
    if (modal && elem->doc) dom_recheck_focus_in(elem->doc->root);
    dom_queue_toggle_task(elem, target.get(), source.get(), DOM_DIALOG_TOGGLE, true);
    dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, elem, elem->parent, "open");
    dom_hide_popovers_for_dialog(elem);
    if (elem->has_attribute("open")) dom_focus_open_popup(elem);
    return make_js_undefined();
}

extern "C" Item dom_core_show_dialog(Item n) { return dom_open_dialog(n, false); }
extern "C" Item dom_core_show_modal(Item n) { return dom_open_dialog(n, true); }

static Item dom_dispatch_dialog_close(Item env_item) {
    JS_ENV_UNPACK(env, env_item);
    RootFrame roots(2);
    Rooted<Item> target(roots, env[0]);
    Rooted<Item> event(roots, js_create_native_event("close", false, false));
    return dom_dispatch_event(target.get(), event.get());
}

static Item dom_dialog_close_open(DomElement* elem, Item target, Item returned, Item invoker = ItemNull) {
    if (!elem->has_attribute("open")) return make_js_undefined();
    RootFrame roots(3);
    Rooted<Item> receiver(roots, target), result(roots, returned), source(roots, invoker);
    JS_RETURN_IF_ERROR(dom_dispatch_before_toggle(receiver.get(), source.get(), false));
    if (!elem->has_attribute("open")) return make_js_undefined();
    if (!is_js_undefined(result.get())) {
        Item stored = dom_dialog_store_return_value(elem, result.get());
        if (item_is_error(stored)) return stored;
    }
    // close changes modal state synchronously; its notification is a later task.
    DomDocument* document = elem->doc;
    DomNodeRef previous_focus{};
    if (elem->rare_ext && (elem->is_dialog_modal() ||
        dom_shadow_including_contains(elem, dom_document_focused_target(document))))
        previous_focus = elem->rare_ext->dialog_previous_focus;
    const char* open_value = elem->get_attribute("open");
    elem->set_dialog_modal(false);
    dom_top_layer_remove(elem);
    elem->remove_attribute("open");
    if (dom_top_modal_dialog(document)) dom_recheck_focus_in(document->root);
    dom_queue_toggle_task(elem, receiver.get(), source.get(), DOM_DIALOG_TOGGLE, false);
    dom_mutation_notify(DOM_JS_MUTATION_ATTRIBUTE, elem, elem->parent, "open", open_value);
    dom_restore_popup_focus(document, previous_focus);
    Item values[] = {receiver.get()};
    js_schedule_native_env(dom_schedule_task, dom_dispatch_dialog_close, 0, values, 1);
    return make_js_undefined();
}

Item dom_form_close_dialog(DomElement* form, DomElement* submitter) {
    if (!dom_element_is_html_tag(form, MARKUP_NAME_FORM) || !dom_node_is_connected(form))
        return (Item){.item = ITEM_FALSE};
    // A dialog outside the form's source tree does not receive its submission.
    DomElement* dialog = nullptr;
    for (DomNode* ancestor = dom_source_parent(form); ancestor; ancestor = dom_source_parent(ancestor)) {
        DomElement* element = ancestor->as_element();
        if (dom_element_is_html_tag(element, MARKUP_NAME_DIALOG)) { dialog = element; break; }
    }
    if (!dialog || !dialog->has_attribute("open")) return (Item){.item = ITEM_FALSE};
    RootFrame roots(2);
    Rooted<Item> target(roots, dom_wrap_element(dialog));
    Rooted<Item> result(roots, make_js_undefined());
    if (dom_element_is_html_tag(submitter, MARKUP_NAME_INPUT) &&
        form_input_kind_is(submitter->get_attribute("type"), FORM_INPUT_KIND_IMAGE)) {
        const DomStyleRareExt* coordinates = submitter->rare_ext;
        char text[64];
        snprintf(text, sizeof(text), "%d,%d",
            math_round_to_int_sat(coordinates ? coordinates->form_image_selected_x : 0.0f),
            math_round_to_int_sat(coordinates ? coordinates->form_image_selected_y : 0.0f));
        result.set(js_name_item(text));
    } else if (const char* value = submitter ? submitter->get_attribute("value") : nullptr) {
        result.set(js_name_item(value));
    }
    Item closed = dom_dialog_close_open(dialog, target.get(), result.get());
    return item_is_error(closed) ? closed : (Item){.item = ITEM_TRUE};
}

extern "C" Item dom_core_form_close_dialog(Item form, Item submitter) {
    return dom_form_close_dialog(dom_op_element(form), dom_op_element(submitter));
}

extern "C" Item dom_core_form_submit_entries(Item form, Item submitter) {
    return dom_form_submit_entries(dom_op_element(form), dom_op_element(submitter));
}

extern "C" Item dom_core_form_submit_method(Item form, Item submitter) {
    return js_name_item(dom_form_submission_method(dom_op_element(form), dom_op_element(submitter)));
}

extern "C" Item dom_core_close_dialog(Item n, Item value) {
    DomElement* elem = dom_op_element(n);
    if (!dom_element_is_html_tag(elem, MARKUP_NAME_DIALOG))
        return dom_raise_type_error("HTMLDialogElement receiver required");
    RootFrame roots(2);
    Rooted<Item> target(roots, n), returned(roots, value);
    if (!is_js_undefined(returned.get())) returned.set(js_to_string(returned.get()));
    if (item_is_error(returned.get())) return returned.get();
    return dom_dialog_close_open(elem, target.get(), returned.get());
}

static Item dom_request_close_dialog(Item receiver, Item value, Item invoker) {
    DomElement* elem = dom_op_element(receiver);
    if (!dom_element_is_html_tag(elem, MARKUP_NAME_DIALOG))
        return dom_raise_type_error("HTMLDialogElement receiver required");
    RootFrame roots(4);
    Rooted<Item> target(roots, receiver), returned(roots, value), event(roots, ItemNull);
    Rooted<Item> source(roots, invoker);
    if (!is_js_undefined(returned.get())) returned.set(js_to_string(returned.get()));
    if (item_is_error(returned.get())) return returned.get();
    DomDocument* doc = elem->doc;
    if (!elem->has_attribute("open") || !dom_node_is_connected(elem) ||
        !dom_doc_has_browsing_context(doc)) return make_js_undefined();
    DomStyleRareExt* state = elem->ensure_rare_ext();
    if (!state) return ItemError;
    if (state->dialog_cancel_dispatching) return make_js_undefined();

    event.set(js_create_native_event("cancel", false, true));
    if (item_is_error(event.get())) return event.get();
    state->dialog_cancel_dispatching = true;
    Item outcome = dom_dispatch_event(target.get(), event.get());
    bool same_request = state->dialog_cancel_dispatching;
    state->dialog_cancel_dispatching = false;
    if (item_is_error(outcome)) return outcome;
    if (outcome.item == ITEM_FALSE || !same_request || elem->doc != doc ||
        !dom_node_is_connected(elem)) return make_js_undefined();
    return dom_dialog_close_open(elem, target.get(), returned.get(), source.get());
}

extern "C" Item dom_core_request_close_dialog(Item receiver, Item value) {
    return dom_request_close_dialog(receiver, value, ItemNull);
}

extern "C" Item dom_core_activate_button_command(Item receiver) {
    DomElement* button = dom_html_button_receiver(receiver);
    if (!button || dom_is_disabled(button) || !dom_button_can_invoke(button) ||
        !button->doc || (!button->doc->state && !dom_doc_has_browsing_context(button->doc)))
        return (Item){.item = ITEM_FALSE};
    DomElement* target = dom_button_command_target(button);
    if (!target) return (Item){.item = ITEM_FALSE};
    const Item handled = {.item = ITEM_TRUE};
    const char* raw = dom_element_attribute_value_ns(button, "", "command");
    DomButtonCommand command = dom_button_command(raw);
    bool popup = command >= DOM_COMMAND_TOGGLE_POPOVER && command <= DOM_COMMAND_HIDE_POPOVER;
    if (command == DOM_COMMAND_UNKNOWN ||
        (command != DOM_COMMAND_CUSTOM && (popup ?
            strcmp(dom_element_namespace_uri(target), "http://www.w3.org/1999/xhtml") != 0 :
            !dom_element_is_html_tag(target, MARKUP_NAME_DIALOG)))) return handled;

    RootFrame roots(4);
    Rooted<Item> source(roots, receiver), destination(roots, dom_wrap_element(target));
    Rooted<Item> event(roots, ItemNull), value(roots, ItemNull);
    if (dom_realm_active()) {
        event.set(js_create_native_command_event(
            js_name_item(command == DOM_COMMAND_CUSTOM ? raw : k_button_commands[command]), source.get()));
        JS_RETURN_IF_ERROR(event.get());
        Item outcome = dom_dispatch_event(destination.get(), event.get());
        JS_RETURN_IF_ERROR(outcome);
        if (outcome.item == ITEM_FALSE) return handled;
    }
    // Canceling the command or disconnecting its target suppresses the default.
    if (!dom_node_is_connected(target) || command == DOM_COMMAND_CUSTOM) return handled;
    if (popup) {
        dom_activate_popover(target, command - DOM_COMMAND_TOGGLE_POPOVER, button);
        return handled;
    }
    if (target->is_popover_open()) return handled;
    if (!target->has_attribute("open")) {
        if (command == DOM_COMMAND_SHOW_MODAL) JS_RETURN_IF_ERROR(dom_open_dialog(destination.get(), true, source.get()));
        return handled;
    }
    if (const char* result = button->get_attribute("value")) value.set(js_name_item(result));
    else value.set(make_js_undefined());
    if (command == DOM_COMMAND_CLOSE)
        JS_RETURN_IF_ERROR(dom_dialog_close_open(target, destination.get(), value.get(), source.get()));
    else if (command == DOM_COMMAND_REQUEST_CLOSE)
        JS_RETURN_IF_ERROR(dom_request_close_dialog(destination.get(), value.get(), source.get()));
    return handled;
}

extern "C" Item dom_core_focus(Item n, Item options) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return ItemNull;
    bool prevent_scroll = get_type_id(options) == LMD_TYPE_MAP &&
        js_is_truthy(dom_realm_get_cstr(options, "preventScroll"));
    return dom_focus_method(elem, true, prevent_scroll);
}

extern "C" Item dom_core_blur(Item n) {
    DomElement* elem = dom_op_element(n);
    return elem ? dom_focus_method(elem, false, false) : ItemNull;
}

extern "C" Item dom_core_set_selection_range(Item n, Item start, Item end, Item dir) {
    DomElement* elem = dom_op_text_control(n);
    if (!elem) return ItemNull;
    // the legacy DOM fallback is a no-op when either required offset is absent;
    // it2i() on an undefined sentinel would otherwise fabricate an offset.
    if (get_type_id(start) == LMD_TYPE_UNDEFINED ||
        get_type_id(end) == LMD_TYPE_UNDEFINED) return make_js_undefined();
    return dom_text_control_set_selection_range_bridge((void*)elem, start, end, dir);
}

extern "C" Item dom_core_set_range_text(Item n, Item replacement, Item start,
                                        Item end, Item mode) {
    DomElement* elem = dom_op_text_control(n);
    return elem ? dom_text_control_set_range_text_bridge((void*)elem, replacement,
        start, end, mode) : ItemNull;
}

extern "C" Item dom_core_set_custom_validity(Item n, Item message) {
    DomElement* elem = dom_op_element(n);
    if (!elem) return make_js_undefined();
    FormControlProp* f = tc_get_or_create_form(elem);
    const char* msg = fn_to_cstr(message);
    if (!msg) msg = "";
    if (f->custom_validity_msg) { mem_free(f->custom_validity_msg); }
    f->custom_validity_msg = mem_strdup(msg, MEM_CAT_DOM);
    return make_js_undefined();
}

// ---------------------------------------------------------------------------
// HTMLSelectElement option-list overloads. `add`, `remove` and `namedItem` name
// Element operations on every other receiver, so the `<select>` test belongs in
// the row: whichever door dispatches, the same receiver decides the same way.
// ---------------------------------------------------------------------------

extern "C" Item dom_core_select_named_item(Item n, Item name_item) {
    DomElement* elem = dom_op_element(n);
    if (!elem || !_is_tag(elem, "select")) return ItemNull;
    const char* name = fn_to_cstr(name_item);
    if (!name || !*name) return ItemNull;
    Item arr = js_array_new(0);
    _collect_options(elem, arr);
    int64_t count = js_array_length(arr);
    for (int64_t i = 0; i < count; i++) {
        Item item = js_elements_get_int(arr, i);
        DomElement* opt = (DomElement*)dom_unwrap_element(item);
        if (!opt) continue;
        const char* opt_id = opt->get_attribute("id");
        if (opt_id && strcmp(opt_id, name) == 0) return item;
        const char* opt_name = opt->get_attribute("name");
        if (opt_name && strcmp(opt_name, name) == 0) return item;
    }
    return ItemNull;
}

extern "C" Item dom_core_select_add(Item n, Item new_item, Item before_item) {
    DomElement* elem = dom_op_element(n);
    if (!elem || !_is_tag(elem, "select")) return ItemNull;
    DomElement* new_opt = (DomElement*)dom_unwrap_element(new_item);
    if (!new_opt || !new_opt->tag_name()) return ItemNull;
    // per spec the argument must be an option or optgroup, otherwise TypeError
    if (!_is_tag(new_opt, "option") && !_is_tag(new_opt, "optgroup")) return ItemNull;
    // inserting an ancestor of the select is a HierarchyRequestError
    for (DomNode* p = (DomNode*)elem; p; p = p->parent) {
        if ((DomElement*)p == new_opt) {
            return dom_raise(js_name_item("HierarchyRequestError"),
                js_name_item("Failed to execute 'add' on 'HTMLSelectElement': "
                    "The new child element contains the parent."));
        }
    }
    // before: absent/null/-1 -> append; a number -> the option at that index;
    // an element -> that element, which must be inside this select.
    DomElement* before_elem = nullptr;
    bool append_at_end = true;
    if (before_item.item != ITEM_NULL && !is_js_undefined(before_item)) {
        TypeId bt = get_type_id(before_item);
        if (bt == LMD_TYPE_INT || bt == LMD_TYPE_INT64 || bt == LMD_TYPE_FLOAT) {
            int idx = _select_index_from_item(before_item);
            if (idx >= 0) {
                Item arr = js_array_new(0);
                _collect_options(elem, arr);
                if (idx < js_array_length(arr)) {
                    before_elem = (DomElement*)dom_unwrap_element(js_elements_get_int(arr, idx));
                    append_at_end = false;
                }
            }
        } else {
            DomElement* be = (DomElement*)dom_unwrap_element(before_item);
            if (be) {
                bool belongs_to_select = false;
                for (DomNode* p = (DomNode*)be; p; p = p->parent) {
                    if (p == (DomNode*)elem) { belongs_to_select = true; break; }
                }
                if (!belongs_to_select) {
                    return dom_raise(js_name_item("NotFoundError"),
                        js_name_item("Failed to execute 'add' on 'HTMLSelectElement': "
                            "The node before which the new node is to be inserted is not a descendant."));
                }
                before_elem = be;
                append_at_end = false;
            }
        }
    }
    if (before_elem == new_opt) return ItemNull; // no-op per spec
    if (append_at_end || !before_elem) {
        dom_append_child_bridge((void*)elem, new_item);
    } else {
        // the resolved option's parent can be an optgroup, not the select itself
        DomNode* insertion_parent = before_elem->parent;
        if (!insertion_parent || !insertion_parent->is_element()) return ItemNull;
        dom_insert_before_bridge((void*)insertion_parent->as_element(),
            new_item, dom_wrap_element(before_elem));
    }
    return ItemNull;
}

extern "C" Item dom_core_select_show_picker(Item n) {
    DomElement* elem = dom_op_element(n);
    if (!elem || !_is_tag(elem, "select")) return ItemNull;
    DocState* state = elem->doc ? elem->doc->state : dom_current_state();
    if (dom_engine_control_is_disabled(state, static_cast<View*>(elem))) {
        return dom_raise(js_name_item("InvalidStateError"),
            js_name_item("showPicker: select is disabled"));
    }

    // Multiple and sized selects render as listboxes; they have no picker to
    // show. The operation still succeeds for a mutable listbox.
    const char* size_attr = elem->get_attribute("size");
    long size = size_attr ? strtol(size_attr, nullptr, 10) : 0;
    if (elem->has_attribute("multiple") || size > 1) {
        return make_js_undefined();
    }
    if (state && dom_is_connected(elem)) {
        tc_ensure_init(elem);
        if (elem->form_storage()) {
            dom_engine_control_open_dropdown(state, static_cast<View*>(elem));
        }
    }
    return make_js_undefined();
}

// remove() is one operation with two meanings: HTMLSelectElement.remove(index)
// unlinks an option, every other receiver self-removes. Both doors used to pick
// between them with their own guard, and the module's copy had to be ordered
// ahead of its generic branch by hand. One row decides for both.
extern "C" Item dom_core_remove_node(Item n, Item index) {
    DomNode* node = (DomNode*)dom_unwrap_element(n);
    if (!node) return ItemNull;
    DomElement* elem = node->as_element();
    if (!elem || !_is_tag(elem, "select")) return dom_remove_bridge((void*)node);

    // HTMLSelectElement overrides ChildNode.remove(): with no argument it does
    // nothing rather than removing the select itself (WPT).
    TypeId t = get_type_id(index);
    int idx = -1;
    if (t == LMD_TYPE_INT) idx = (int)it2i(index); // INT_CAST_OK: index
    else if (t == LMD_TYPE_FLOAT) {
        // remove(index) may receive an inline float from JS Number lowering,
        // so decode through Item instead of dereferencing.
        idx = (int)it2d(index); // INT_CAST_OK: index
    }
    if (idx < 0) return ItemNull;
    Item arr = js_array_new(0);
    _collect_options(elem, arr);
    if (idx >= js_array_length(arr)) return ItemNull;
    DomElement* opt = (DomElement*)dom_unwrap_element(js_elements_get_int(arr, idx));
    if (!opt || !opt->parent) return ItemNull;
    DomElement* parent = (DomElement*)opt->parent;
    DomNode* on = (DomNode*)opt;
    dom_pre_remove(on);
    if (on->prev_sibling) on->prev_sibling->next_sibling = on->next_sibling;
    else parent->first_child = on->next_sibling;
    if (on->next_sibling) on->next_sibling->prev_sibling = on->prev_sibling;
    else parent->last_child = on->prev_sibling;
    on->parent = nullptr; on->next_sibling = nullptr; on->prev_sibling = nullptr;
    dom_mutation_notify();
    return ItemNull;
}

extern "C" Item dom_element_operation_impl(Item elem_item,
        JubeDomElementOperation operation, Item* args, int argc) {
    DomNode* node = (DomNode*)dom_unwrap_element(elem_item);
    if (!node) {
        log_error("js-dom-operation: receiver is not a DOM node");
        return ItemNull;
    }
    DomElement* elem = node->as_element(); // may be nullptr for text/comment nodes

    // remove() is two operations behind one name; the row decides which, so the
    // select overload can no longer be shadowed by ordering in either door.
    if (operation == JUBE_DOM_REMOVE) {
        return dom_core_remove_node(elem_item, argc > 0 ? args[0] : make_js_undefined());
    }

    // v12: contains(other) → boolean (works on any node type)
    if (operation == JUBE_DOM_CONTAINS) {
        if (argc < 1) return (Item){.item = ITEM_FALSE};
        return dom_core_contains_op(elem_item, args[0]);
    }

    if (operation == JUBE_DOM_GET_ROOT_NODE) {
        return dom_core_get_root_node(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    // Structural equality is a Node operation, so it must remain available to
    // text and comment wrappers before the Element-only method handling below.
    if (operation == JUBE_DOM_IS_EQUAL_NODE) {
        if (argc < 1) return (Item){.item = ITEM_FALSE};
        return dom_core_equal_node(elem_item, args[0]);
    }

    // Node identity is a published capability, not a name-selected host call;
    // keep wrapper identity tied to the underlying node (D7.2.2).
    if (operation == JUBE_DOM_IS_SAME_NODE) {
        if (argc < 1) return (Item){.item = ITEM_FALSE};
        return dom_core_same_node_op(elem_item, args[0]);
    }

    // CharacterData.replaceData(offset, count, data) — text nodes only.
    if (node->is_text() && operation == JUBE_DOM_REPLACE_DATA) {
        return dom_core_replace_data(elem_item, argc >= 1 ? args[0] : make_js_undefined(), argc >= 2 ? args[1] : make_js_undefined(), argc >= 3 ? args[2] : make_js_undefined());
    }
    if (node->is_text() && operation == JUBE_DOM_INSERT_DATA) {
        return dom_core_insert_data(elem_item, argc >= 1 ? args[0] : make_js_undefined(), argc >= 2 ? args[1] : make_js_undefined());
    }
    if (node->is_text() && operation == JUBE_DOM_APPEND_DATA) {
        return dom_core_append_data(elem_item, argc >= 1 ? args[0] : make_js_undefined());
    }
    if (node->is_text() && operation == JUBE_DOM_DELETE_DATA) {
        return dom_core_delete_data(elem_item, argc >= 1 ? args[0] : make_js_undefined(), argc >= 2 ? args[1] : make_js_undefined());
    }
    if (node->is_text() && operation == JUBE_DOM_SUBSTRING_DATA) {
        return dom_core_substring_data(elem_item, argc >= 1 ? args[0] : make_js_undefined(), argc >= 2 ? args[1] : make_js_undefined());
    }
    if (node->is_text() && operation == JUBE_DOM_SPLIT_TEXT) {
        return dom_core_split_text(elem_item, argc >= 1 ? args[0] : make_js_undefined());
    }

    // EventTarget is a Node capability, so text/comment nodes must reach the
    // same typed call targets before Element-only operations begin (D7.2.2).
    if (operation == JUBE_DOM_ADD_EVENT_LISTENER) {
        return argc >= 2
            ? dom_add_event_listener_bridge(elem_item, args[0], args[1], argc > 2 ? args[2] : ItemNull)
            : make_js_undefined();
    }
    if (operation == JUBE_DOM_REMOVE_EVENT_LISTENER) {
        return argc >= 2
            ? dom_remove_event_listener_bridge(elem_item, args[0], args[1], argc > 2 ? args[2] : ItemNull)
            : make_js_undefined();
    }
    if (operation == JUBE_DOM_DISPATCH_EVENT) {
        if (argc >= 1) return dom_core_dispatch_op(elem_item, args[0]);
        return (Item){.item = ITEM_FALSE};
    }

    // replaceWith(...nodes) — replace this node in its parent's children with
    // the given nodes (or strings, coerced to text). Per DOM §4.2.7 "ChildNode".
    // Per spec this performs a removal + (pre-)insert, which is observably
    // distinct from a no-op for live ranges anchored inside `node` even when
    // the only argument is `node` itself.
    if (operation == JUBE_DOM_REPLACE_WITH) {
        return dom_replace_with_bridge((void*)node, args, argc);
    }

    if (operation == JUBE_DOM_AFTER) {
        return dom_child_node_insert_relative(
            node, args, argc, JS_DOM_CHILD_NODE_AFTER);
    }

    if (operation == JUBE_DOM_BEFORE) {
        return dom_child_node_insert_relative(
            node, args, argc, JS_DOM_CHILD_NODE_BEFORE);
    }

    // All remaining methods require an element node
    if (!elem) {
        log_debug("js-dom-operation: operation %d called on non-element node", (int)operation);
        return ItemNull;
    }

    if (operation == JUBE_DOM_ATTACH_SHADOW) {
        return dom_core_attach_shadow(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    // getAttribute(name) → string or null
    if (operation == JUBE_DOM_GET_ATTRIBUTE) {
        if (argc < 1) return ItemNull;
        return dom_core_get_attribute(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    // setAttribute(name, value)
    if (operation == JUBE_DOM_SET_ATTRIBUTE) {
        if (argc < 2) return ItemNull;
        return dom_core_set_attribute(elem_item, argc > 0 ? args[0] : ItemNull, argc > 1 ? args[1] : ItemNull);
    }

    // Namespaced attributes retain URI identity separately from the renderer's
    // qualified-name attribute store.
    if (operation == JUBE_DOM_SET_ATTRIBUTE_NS) {
        if (argc < 3) return ItemNull;
        return dom_core_set_attribute_ns(elem_item, argc >= 1 ? args[0] : ItemNull, argc >= 2 ? args[1] : ItemNull, argc >= 3 ? args[2] : ItemNull);
    }

    if (operation == JUBE_DOM_GET_ATTRIBUTE_NS) {
        if (argc < 2) return ItemNull;
        return dom_core_get_attribute_ns(elem_item, argc >= 1 ? args[0] : ItemNull, argc >= 2 ? args[1] : ItemNull);
    }

    if (operation == JUBE_DOM_REMOVE_ATTRIBUTE_NS) {
        if (argc < 2) return ItemNull;
        return dom_core_remove_attribute_ns(elem_item, argc >= 1 ? args[0] : ItemNull, argc >= 2 ? args[1] : ItemNull);
    }

    // hasAttribute(name) → boolean
    if (operation == JUBE_DOM_HAS_ATTRIBUTE) {
        if (argc < 1) return (Item){.item = ITEM_FALSE};
        return dom_core_has_attribute(elem_item, argc >= 1 ? args[0] : ItemNull);
    }

    // getAttributeNames() → array of attribute name strings (DOM §4.9)
    if (operation == JUBE_DOM_GET_ATTRIBUTE_NAMES) {
        return dom_core_attribute_names(elem_item);
    }

    // removeAttribute(name)
    if (operation == JUBE_DOM_REMOVE_ATTRIBUTE) {
        if (argc < 1) return ItemNull;
        return dom_core_remove_attribute(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    // getElementsByTagName(tagName) — descendants of this element
    if (operation == JUBE_DOM_GET_ELEMENTS_BY_TAG_NAME) {
        if (argc < 1) return ItemNull;
        return dom_core_elements_by_tag_name(elem_item, args[0]);
    }

    // getElementsByClassName(className) — descendants of this element
    if (operation == JUBE_DOM_GET_ELEMENTS_BY_CLASS_NAME) {
        if (argc < 1) return ItemNull;
        return dom_core_elements_by_class_name(elem_item, args[0]);
    }

    // querySelector(selector) — from this element
    if (operation == JUBE_DOM_QUERY_SELECTOR) {
        if (argc < 1) return ItemNull;
        return dom_core_query_selector(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    // querySelectorAll(selector) — from this element
    if (operation == JUBE_DOM_QUERY_SELECTOR_ALL) {
        if (argc < 1) return ItemNull;
        return dom_core_query_selector_all(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    // matches(selector) → boolean
    if (operation == JUBE_DOM_MATCHES) {
        if (argc < 1) return (Item){.item = ITEM_FALSE};
        return dom_core_matches(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    // closest(selector) → element or null
    if (operation == JUBE_DOM_CLOSEST) {
        if (argc < 1) return ItemNull;
        return dom_core_closest(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    if (operation == JUBE_DOM_APPEND_CHILD) {
        return dom_core_append_child(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    if (operation == JUBE_DOM_REMOVE_CHILD) {
        return dom_core_remove_child_op(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    if (operation == JUBE_DOM_INSERT_BEFORE) {
        return dom_core_insert_before_op(elem_item,
            argc > 0 ? args[0] : ItemNull, argc > 1 ? args[1] : ItemNull);
    }

    // hasChildNodes() → boolean
    if (operation == JUBE_DOM_HAS_CHILD_NODES) {
        return dom_core_has_child_nodes(elem_item);
    }

    if (operation == JUBE_DOM_NORMALIZE) {
        return dom_core_normalize(elem_item);
    }

    if (operation == JUBE_DOM_CLONE_NODE) {
        return dom_core_clone_node(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    // v12b: replaceChild(newChild, oldChild)
    if (operation == JUBE_DOM_REPLACE_CHILD) {
        if (argc < 2) return ItemNull;
        return dom_core_replace_child(elem_item, args[0], args[1]);
    }

    // v12b: toggleAttribute(name [, force])
    if (operation == JUBE_DOM_TOGGLE_ATTRIBUTE) {
        if (argc < 1) return (Item){.item = ITEM_FALSE};
        return dom_core_toggle_attribute(elem_item, argc >= 1 ? args[0] : make_js_undefined(), argc >= 2 ? args[1] : make_js_undefined());
    }

    // v12b: insertAdjacentElement(position, newElement)
    if (operation == JUBE_DOM_INSERT_ADJACENT_ELEMENT) {
        if (argc < 2) return ItemNull;
        return dom_core_insert_adjacent_element(elem_item, args[0], args[1]);
    }

    // v12b: insertAdjacentHTML(position, text)
    if (operation == JUBE_DOM_INSERT_ADJACENT_HTML) {
        if (argc < 2) return ItemNull;
        return dom_core_insert_adjacent_html(elem_item, args[0], args[1]);
    }

    // SVG member records land here with an explicit operation; keeping their
    // native-object construction in this one target prevents property reads
    // and calls from diverging (D7.2.2).
    if (dom_element_is_svg(elem) && operation == JUBE_DOM_CREATE_SVG_MATRIX) {
        return dom_core_svg_create_matrix(elem_item);
    }
    if (dom_element_is_svg(elem) && operation == JUBE_DOM_CREATE_SVG_POINT) {
        return dom_core_svg_create_point(elem_item);
    }
    if (dom_element_is_svg(elem) && operation == JUBE_DOM_CREATE_SVG_TRANSFORM) {
        return dom_core_svg_create_transform(elem_item);
    }
    if (dom_element_is_svg(elem) && operation == JUBE_DOM_CREATE_SVG_TRANSFORM_FROM_MATRIX) {
        return dom_core_svg_create_transform_from_matrix(elem_item, argc >= 1 ? args[0] : ItemNull);
    }
    if (dom_element_is_svg(elem) && operation == JUBE_DOM_GET_BBOX) {
        return dom_core_svg_bbox(elem_item);
    }
    if (dom_element_is_svg(elem) && operation == JUBE_DOM_GET_CTM) {
        return dom_core_svg_ctm(elem_item);
    }
    if (dom_element_is_svg(elem) && operation == JUBE_DOM_GET_SCREEN_CTM) {
        return dom_core_svg_screen_ctm(elem_item);
    }
    if (elem->tag() == MARKUP_NAME_SVG) {
        if (operation == JUBE_DOM_PAUSE_ANIMATIONS || operation == JUBE_DOM_UNPAUSE_ANIMATIONS) {
            dom_engine_svg_animation_pause(elem, operation == JUBE_DOM_PAUSE_ANIMATIONS);
            return make_js_undefined();
        }
        if (operation == JUBE_DOM_ANIMATIONS_PAUSED) return Item{.item = dom_engine_svg_animation_paused(elem) ? ITEM_TRUE : ITEM_FALSE};
        if (operation == JUBE_DOM_GET_CURRENT_TIME) return push_d(dom_engine_svg_animation_current_time(elem));
        if (operation == JUBE_DOM_SET_CURRENT_TIME) {
            double seconds = 0.0;
            if (!argc) return dom_raise_type_error("setCurrentTime requires one argument");
            JS_ASSIGN_OR_RETURN(numeric, js_to_number(args[0]));
            if (!item_try_to_double(numeric, &seconds) || !isfinite(seconds) || fabs(seconds) > FLT_MAX)
                return dom_raise_type_error("setCurrentTime requires a finite time");
            dom_engine_svg_animation_set_time(elem, (float)seconds);
            return make_js_undefined();
        }
    }
    if (dom_element_is_svg(elem)) {
        if (operation == JUBE_DOM_GET_TARGET_ELEMENT) {
            DomElement* target = dom_engine_svg_animation_target_element(elem);
            return target ? dom_wrap_element(target) : ItemNull;
        }
        if (operation == JUBE_DOM_GET_START_TIME) {
            double seconds;
            return dom_engine_svg_animation_start_time(elem, &seconds) ? push_d(seconds) :
                dom_raise_exception("InvalidStateError", "The animation has no current interval");
        }
        if (operation == JUBE_DOM_GET_SIMPLE_DURATION) {
            double seconds = dom_engine_svg_animation_simple_duration(elem);
            return isfinite(seconds) ? push_d(seconds) :
                dom_raise_exception("NotSupportedError", "The animation has no finite simple duration");
        }
        if (operation == JUBE_DOM_GET_CURRENT_TIME) return push_d(dom_engine_svg_animation_current_time(elem));
    }
    if (dom_element_is_svg(elem) && (operation == JUBE_DOM_BEGIN_ELEMENT ||
        operation == JUBE_DOM_BEGIN_ELEMENT_AT || operation == JUBE_DOM_END_ELEMENT ||
        operation == JUBE_DOM_END_ELEMENT_AT)) {
        double offset = 0.0;
        if (operation == JUBE_DOM_BEGIN_ELEMENT_AT || operation == JUBE_DOM_END_ELEMENT_AT) {
            if (!argc) return dom_raise_type_error("Animation timing requires one argument");
            JS_ASSIGN_OR_RETURN(numeric, js_to_number(args[0]));
            if (!item_try_to_double(numeric, &offset) || !isfinite(offset) || fabs(offset) > FLT_MAX)
                return dom_raise_type_error("Animation timing requires a finite offset");
            offset = (float)offset;
        }
        dom_engine_svg_animation_begin_end(elem, operation == JUBE_DOM_END_ELEMENT ||
            operation == JUBE_DOM_END_ELEMENT_AT, offset);
        // the shared DOM publication boundary maps JS void to Lambda null.
        return make_js_undefined();
    }

    // getBoundingClientRect() — returns {top, left, right, bottom, width, height}
    // Walks parent chain to compute absolute position.
    if (operation == JUBE_DOM_GET_BOUNDING_CLIENT_RECT) return dom_core_bounding_box(elem_item);

    if (operation == JUBE_DOM_SCROLL_INTO_VIEW) {
        return dom_scroll_into_view_with_options(dom_op_element(elem_item), args, argc);
    }

    if (operation == JUBE_DOM_SCROLL ||
        operation == JUBE_DOM_SCROLL_TO ||
        operation == JUBE_DOM_SCROLL_BY) {
        return dom_scroll_operation_bridge(elem_item, operation, args, argc);
    }

    if (operation == JUBE_DOM_COMPARE_DOCUMENT_POSITION) {
        return dom_core_compare_document_position(elem_item,
            argc > 0 ? args[0] : ItemNull);
    }

    // append(...nodes) — ParentNode.append(), accepts multiple args and strings
    if (operation == JUBE_DOM_APPEND) {
        return dom_append_variadic_bridge((void*)elem, args, argc);
    }
    if (operation == JUBE_DOM_REPLACE_CHILDREN) {
        return dom_replace_children(elem_item, args, argc);
    }

    // prepend(...nodes) — ParentNode.prepend()
    if (operation == JUBE_DOM_PREPEND) {
        return dom_prepend_variadic_bridge((void*)elem, args, argc);
    }

    // getClientRects() — returns array containing single DOMRect (same as getBoundingClientRect)
    if (operation == JUBE_DOM_GET_CLIENT_RECTS) return dom_core_client_rects(elem_item);

    if (operation == JUBE_DOM_TEXT_CONTROL_CARET_BOUNDS &&
        tc_is_text_control_elem(elem)) {
        return dom_core_text_control_caret_bounds(elem_item);
    }
    if (operation == JUBE_DOM_TEXT_CONTROL_BOUNDARY_FROM_POINT &&
        tc_is_text_control_elem(elem)) {
        return dom_core_text_control_boundary_from_point(elem_item, argc >= 1 ? args[0] : (Item){.item = i2it(0)}, argc >= 2 ? args[1] : (Item){.item = i2it(0)});
    }
    if (operation == JUBE_DOM_BOUNDARY_FROM_POINT) {
        return dom_core_boundary_from_point(elem_item,
            argc >= 1 ? args[0] : (Item){.item = i2it(0)},
            argc >= 2 ? args[1] : (Item){.item = i2it(0)},
            argc >= 3 ? args[2] : make_js_undefined());
    }

    if (operation == JUBE_DOM_FOCUS) {
        return dom_core_focus(elem_item, argc > 0 ? args[0] : ItemNull);
    }
    if (operation == JUBE_DOM_BLUR) {
        return dom_core_blur(elem_item);
    }

    if(operation==JUBE_DOM_SET_POINTER_CAPTURE||operation==JUBE_DOM_RELEASE_POINTER_CAPTURE||operation==JUBE_DOM_HAS_POINTER_CAPTURE) {
        if(!argc) return dom_raise_type_error("Pointer capture requires a pointer ID");
        JS_ASSIGN_OR_RETURN(numeric,js_to_number(args[0]));
        double number=0;item_try_to_double(numeric,&number);
        // WebIDL long conversion wraps after truncation, including nonfinite values to zero.
        double integer=isfinite(number)?fmod(trunc(number),4294967296.0):0;
        if(integer<0) integer+=4294967296.0;
        int32_t id=integer>=2147483648.0?(int32_t)(integer-4294967296.0):(int32_t)integer;
        unsigned op=operation==JUBE_DOM_SET_POINTER_CAPTURE?0:operation==JUBE_DOM_RELEASE_POINTER_CAPTURE?1:2;
        int status=dom_engine_pointer_capture(elem,id,op);
        if(status<0) return dom_raise_named(status==-1?"NotFoundError":"InvalidStateError","Pointer capture target or ID is unavailable");
        return op==2?Item{.item=b2it(status!=0)}:make_js_undefined();
    }

    // HTMLElement.click() — synthesise and dispatch a `click` MouseEvent
    // (bubbles, cancelable, composed). Per the HTML spec §6.4.4, calling
    // click() on a disabled form control is a no-op (no event fires).
    if (operation == JUBE_DOM_CLICK) {
        return dom_click_method_bridge(elem_item);
    }

    if (operation == JUBE_DOM_SHOW_POPOVER) {
        return dom_core_show_popover_options(elem_item, argc ? args[0] : make_js_undefined());
    }

    if (operation == JUBE_DOM_HIDE_POPOVER) {
        return dom_core_hide_popover(elem_item);
    }

    if (operation == JUBE_DOM_SHOW_MODAL) {
        return dom_core_show_modal(elem_item);
    }

    // getElementById(id) — for DocumentFragment hosts. The DOM spec puts
    // this on NonElementParentNode (Document + DocumentFragment). For
    // every other element it is undefined; we still implement it as a
    // tree-scoped lookup since several WPT tests use the synthetic
    // `#document-fragment` element returned by `createDocumentFragment`.
    if (operation == JUBE_DOM_GET_ELEMENT_BY_ID) {
        if (argc < 1) return ItemNull;
        return dom_core_get_element_by_id(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    if (operation == JUBE_DOM_SET_SELECTION_RANGE) {
        return dom_core_set_selection_range(elem_item,
            argc >= 1 ? args[0] : make_js_undefined(),
            argc >= 2 ? args[1] : make_js_undefined(),
            argc >= 3 ? args[2] : make_js_undefined());
    }

    if (operation == JUBE_DOM_SET_RANGE_TEXT) {
        return dom_core_set_range_text(elem_item,
            argc >= 1 ? args[0] : make_js_undefined(),
            argc >= 2 ? args[1] : make_js_undefined(),
            argc >= 3 ? args[2] : make_js_undefined(),
            argc >= 4 ? args[3] : make_js_undefined());
    }

    // select() — text controls only. Selects the entire value and focuses.
    if (operation == JUBE_DOM_SELECT && tc_is_text_control_elem(elem)) {
        return dom_core_text_control_select(elem_item);
    }

    // ----------------------------------------------------------------
    // F-4: Constraint Validation methods
    // ----------------------------------------------------------------

    if (operation == JUBE_DOM_SET_CUSTOM_VALIDITY) {
        return dom_core_set_custom_validity(elem_item,
            argc > 0 ? args[0] : make_js_undefined());
    }

    // ----------------------------------------------------------------
    // F-3: form.reset() — fire `reset` event (cancelable), then run reset
    // algorithm on all listed form controls.
    // ----------------------------------------------------------------
    if (operation == JUBE_DOM_RESET && elem->tag_name() && str_icmp_cstr(elem->tag_name(), "form") == 0) {
        return dom_form_reset_bridge(elem_item);
    }

    if (operation == JUBE_DOM_SUBMIT && elem->tag_name() &&
        str_icmp_cstr(elem->tag_name(), "form") == 0) {
        return dom_form_submit_bridge(elem_item);
    }
    if (operation == JUBE_DOM_REQUEST_SUBMIT && elem->tag_name() &&
        str_icmp_cstr(elem->tag_name(), "form") == 0) {
        return dom_form_request_submit_bridge(elem_item,
            argc >= 1 ? args[0] : make_js_undefined());
    }

    // checkValidity(): fire invalid event if not valid, return bool
    if (operation == JUBE_DOM_CHECK_VALIDITY) {
        return dom_check_validity_bridge(elem_item);
    }

    // reportValidity(): same as checkValidity() in headless (no UI feedback)
    if (operation == JUBE_DOM_REPORT_VALIDITY) {
        return dom_report_validity_bridge(elem_item);
    }

    if (operation == JUBE_DOM_NAMED_ITEM) {
        return dom_core_select_named_item(elem_item, argc > 0 ? args[0] : ItemNull);
    }

    if (operation == JUBE_DOM_ADD) {
        return dom_core_select_add(elem_item,
            argc > 0 ? args[0] : ItemNull, argc > 1 ? args[1] : ItemNull);
    }

    log_debug("js-dom-operation: unsupported operation %d", (int)operation);
    return ItemNull;
}

// ============================================================================
// DOMTokenList API (v12)
// ============================================================================

static bool dom_token_list_token_matches(const DomCollectionVArray* collection,
                                         StrView token, StrView candidate) {
    if (!collection || !token.str || !candidate.str) return false;
    if (collection->kind == DOM_VARRAY_REL_LIST) {
        return str_icmp(token.str, token.length, candidate.str, candidate.length) == 0;
    }
    return strview_eq(&token, &candidate);
}

static bool dom_token_list_contains_token(const DomCollectionVArray* collection, StrView candidate) {
    StrView value = dom_token_list_value(collection);
    for (StrView token = dom_token_list_next(value); token.length; token = dom_token_list_next(value)) {
        if (dom_token_list_token_matches(collection, token, candidate)) return true;
    }
    return false;
}

static bool dom_token_list_rewrite(DomCollectionVArray* collection, StrView remove_token,
                                    StrView append_token, bool* removed) {
    if (removed) *removed = false;
    DomElement* elem = collection ? dom_collection_varray_owner(collection) : nullptr;
    const char* attr_name = dom_token_list_attribute_name(collection);
    if (!elem || !attr_name) return false;
    StrView source = dom_token_list_value(collection);
    StrBuf* normalized = strbuf_new_cap(source.length + append_token.length + 2);
    if (!normalized) return false;
    StrView remaining = source;
    for (StrView token = dom_token_list_next(remaining); token.length; token = dom_token_list_next(remaining)) {
        if (remove_token.str && dom_token_list_token_matches(collection, token, remove_token)) {
            if (removed) *removed = true;
            continue;
        }
        if (normalized->length) strbuf_append_char(normalized, ' ');
        strbuf_append_str_n(normalized, token.str, token.length);
    }
    if (append_token.length) {
        if (normalized->length) strbuf_append_char(normalized, ' ');
        strbuf_append_str_n(normalized, append_token.str, append_token.length);
    }
    if (collection->kind == DOM_VARRAY_PART_LIST) {
        // A part attribute in another namespace can have the same qualified name.
        JS_ROOTS(roots, value, dom_string_from_view({normalized->str, normalized->length}));
        strbuf_free(normalized);
        return !item_is_error(value.get()) && !item_is_error(dom_core_set_attribute_ns(
            collection->owner, ItemNull, js_name_item(attr_name), value.get()));
    }
    DomAttributeOldValue old_value(source);
    bool written = elem->set_attribute(attr_name, {normalized->str, normalized->length});
    if (written) dom_notify_mutation_detail_n(DOM_JS_MUTATION_ATTRIBUTE, elem, elem->parent,
        attr_name, old_value.get(), old_value.view().length);
    strbuf_free(normalized);
    return written;
}

static bool dom_link_rel_is_supported(const char* token) {
    static const char* supported[] = {
        "alternate", "author", "canonical", "dns-prefetch", "external", "help",
        "icon", "license", "manifest", "modulepreload", "next", "nofollow",
        "noopener", "noreferrer", "opener", "pingback", "preconnect", "prefetch",
        "preload", "prerender", "prev", "search", "stylesheet", "tag",
    };
    if (!token || !token[0]) return false;
    for (size_t index = 0; index < sizeof(supported) / sizeof(supported[0]); index++) {
        if (str_icmp(token, strlen(token), supported[index], strlen(supported[index])) == 0) {
            return true;
        }
    }
    return false;
}

static Item js_token_list_operation(DomCollectionVArray* collection,
                                    JubeDomTokenListOperation operation,
                                    Item* args, int argc) {
    const char* attr_name = dom_token_list_attribute_name(collection);
    if (!attr_name) return ItemNull;

    if (operation == JUBE_DOM_TOKEN_LIST_SET_VALUE)
        return dom_core_set_attribute_ns(collection->owner, ItemNull, js_name_item(attr_name),
            argc ? args[0] : make_js_undefined());

    if (operation == JUBE_DOM_TOKEN_LIST_ADD) {
        for (int index = 0; index < argc; index++) {
            StrView token = dom_item_text_view(args[index]);
            if (token.length && !dom_token_list_contains_token(collection, token)) {
                dom_token_list_rewrite(collection, {}, token, nullptr);
            }
        }
        return ItemNull;
    }

    if (operation == JUBE_DOM_TOKEN_LIST_REMOVE) {
        for (int index = 0; index < argc; index++) {
            StrView token = dom_item_text_view(args[index]);
            // Removing a token that is not present leaves the token set and its
            // content attribute unchanged, so it must not publish a DOM mutation.
            if (token.length && dom_token_list_contains_token(collection, token)) {
                dom_token_list_rewrite(collection, token, {}, nullptr);
            }
        }
        return ItemNull;
    }

    if (operation == JUBE_DOM_TOKEN_LIST_TOGGLE) {
        if (argc < 1) return (Item){.item = ITEM_FALSE};
        StrView token = dom_item_text_view(args[0]);
        if (!token.length) return (Item){.item = ITEM_FALSE};
        bool present = dom_token_list_contains_token(collection, token);
        bool add_token = argc >= 2 ? js_is_truthy(args[1]) : !present;
        if (add_token && !present) dom_token_list_rewrite(collection, {}, token, nullptr);
        if (!add_token && present) dom_token_list_rewrite(collection, token, {}, nullptr);
        return (Item){.item = b2it(add_token ? 1 : 0)};
    }

    if (operation == JUBE_DOM_TOKEN_LIST_CONTAINS) {
        StrView token = argc > 0 ? dom_item_text_view(args[0]) : StrView{};
        return (Item){.item = b2it(dom_token_list_contains_token(collection, token))};
    }

    if (operation == JUBE_DOM_TOKEN_LIST_ITEM) {
        if (argc < 1) return ItemNull;
        const char* token_start = nullptr;
        size_t token_len = 0;
        if (!dom_token_list_token_at(collection, it2i(args[0]), &token_start, &token_len)) {
            return ItemNull;
        }
        return dom_string_from_view({token_start, token_len});
    }

    if (operation == JUBE_DOM_TOKEN_LIST_REPLACE) {
        StrView old_token = argc > 0 ? dom_item_text_view(args[0]) : StrView{};
        StrView new_token = argc > 1 ? dom_item_text_view(args[1]) : StrView{};
        if (!old_token.length || !new_token.length ||
                !dom_token_list_contains_token(collection, old_token)) {
            return (Item){.item = ITEM_FALSE};
        }
        if (!dom_token_list_token_matches(collection, old_token, new_token)) {
            dom_token_list_rewrite(collection, old_token,
                dom_token_list_contains_token(collection, new_token) ? StrView{} : new_token, nullptr);
        }
        return (Item){.item = ITEM_TRUE};
    }

    if (operation == JUBE_DOM_TOKEN_LIST_TO_STRING) {
        StrView value = dom_token_list_value(collection);
        return value.str ? dom_string_from_view(value) : js_name_item("");
    }

    if (operation == JUBE_DOM_TOKEN_LIST_ITERATOR) {
        RootFrame roots(1);
        Rooted<Item> values(roots, js_array_new(0));
        StrView value = dom_token_list_value(collection);
        for (StrView token = dom_token_list_next(value); token.length; token = dom_token_list_next(value)) {
            js_array_push(values.get(), dom_string_from_view(token));
        }
        return js_get_iterator(values.get());
    }

    if (operation == JUBE_DOM_TOKEN_LIST_SUPPORTS) {
        const char* token = argc > 0 ? fn_to_cstr(args[0]) : nullptr;
        return (Item){.item = b2it(collection->kind == DOM_VARRAY_REL_LIST &&
            !dom_identifier_has_nul(argc > 0 ? args[0] : ItemNull) && dom_link_rel_is_supported(token))};
    }

    log_error("js-token-list-operation: invalid operation %d", (int)operation);
    return ItemNull;
}

extern "C" Item dom_token_list_operation(Item receiver, int operation,
                                           Item* args, int argc) {
    if (get_type_id(receiver) != LMD_TYPE_VARRAY || !receiver.varray) {
        return ItemNull;
    }
    DomCollectionVArray* collection = (DomCollectionVArray*)receiver.varray->data;
    return js_token_list_operation(collection, (JubeDomTokenListOperation)operation,
        args, argc);
}

extern "C" Item dom_classlist_get_property(Item elem_item, Item prop_name) {
    DomElement* elem = (DomElement*)dom_unwrap_element(elem_item);
    if (!elem) return ItemNull;

    const char* prop = fn_to_cstr(prop_name);
    if (!prop) return ItemNull;

    // length
    if (strcmp(prop, "length") == 0) {
        return (Item){.item = i2it(dom_token_list_count(elem->get_attribute_view("class")))};
    }

    // value — space-separated class string
    if (strcmp(prop, "value") == 0) {
        return js_classlist_value_item(elem);
    }

    // numeric index → item(index)
    // (not common but classList[0] should work)

    log_debug("dom_classlist_get_property: unknown property '%s'", prop);
    return ItemNull;
}

// ============================================================================
// dataset API (v12)
// ============================================================================

// Helper: convert camelCase to data-kebab-case attribute name
// e.g., "fooBar" → "data-foo-bar"
static void camel_to_data_attr(const char* camel, char* buf, size_t buf_size) {
    size_t pos = 0;
    // prefix with "data-"
    const char* prefix = "data-";
    size_t plen = 5;
    if (buf_size <= plen) { buf[0] = '\0'; return; }
    memcpy(buf, prefix, plen);
    pos = plen;

    for (const char* p = camel; *p && pos < buf_size - 2; p++) {
        if (isupper((unsigned char)*p)) {
            buf[pos++] = '-';
            buf[pos++] = (char)tolower((unsigned char)*p);
        } else {
            buf[pos++] = *p;
        }
    }
    buf[pos] = '\0';
}

extern "C" Item dom_dataset_get_property(Item elem_item, Item prop_name) {
    DomElement* elem = (DomElement*)dom_unwrap_element(elem_item);
    if (!elem) return ItemNull;

    const char* prop = fn_to_cstr(prop_name);
    if (!prop) return ItemNull;

    char attr_name[256];
    camel_to_data_attr(prop, attr_name, sizeof(attr_name));

    StrView value = elem->get_attribute_view(attr_name);
    if (value.str) return dom_string_from_view(value);
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item dom_dataset_set_property(Item elem_item, Item prop_name, Item value) {
    DomElement* elem = (DomElement*)dom_unwrap_element(elem_item);
    if (!elem) return ItemNull;

    RootFrame roots(3);
    Rooted<Item> receiver(roots, elem_item), key(roots, prop_name), converted(roots, js_to_string(value));
    JS_RETURN_IF_ERROR(converted.get());
    const char* prop = fn_to_cstr(key.get());
    if (!prop || dom_identifier_has_nul(key.get())) return ItemNull;
    StrView attr_value = dom_item_text_view(converted.get());

    char attr_name[256];
    camel_to_data_attr(prop, attr_name, sizeof(attr_name));

    // dataset and setAttribute share dependency-aware metadata writes and observer delivery.
    if (dom_try_set_attribute_without_layout(elem, attr_name, attr_value)) return converted.get();
    DomAttributeOldValue old_value(elem, attr_name);
    if (!elem->set_attribute(attr_name, attr_value)) return ItemNull;
    // Dataset writes must expose their data-* name so MutationObserver
    // consumers can suppress their own bookkeeping mutations.
    dom_notify_mutation_detail_n(DOM_JS_MUTATION_ATTRIBUTE, elem, elem->parent,
        attr_name, old_value.get(), old_value.view().length);
    return converted.get();
}

// ============================================================================
// location API (v12) — document.URL / document.location
// ============================================================================

extern "C" Item dom_location_get_property(Item prop_name) {
    if (!_js_current_document) {
        log_debug("dom_location_get_property: no document set");
        return js_name_item("");
    }

    const char* prop = fn_to_cstr(prop_name);
    if (!prop) return js_name_item("");

    Url* url = _js_current_document->url;
    if (!url) {
        log_debug("dom_location_get_property: document has no URL");
        return js_name_item("");
    }

    {
        Item url_component = ItemNull;
        if (js_url_component_item(url, prop, &url_component)) return url_component;
    }

    log_debug("dom_location_get_property: unknown property '%s'", prop);
    return js_name_item("");
}

static Url* dom_make_fallback_url(const char* raw_url) {
    if (!raw_url) return nullptr;

    Url* url = url_create();
    if (!url) return nullptr;

    const char* query = strchr(raw_url, '?');
    const char* hash = strchr(raw_url, '#');
    const char* end = raw_url + strlen(raw_url);
    const char* path_end = end;
    if (query && (!hash || query < hash)) path_end = query;
    else if (hash) path_end = hash;

    size_t pathname_len = (size_t)(path_end - raw_url);
    char* pathname = mem_dup_n(raw_url, pathname_len, MEM_CAT_DOM);

    url->href = url_create_string(raw_url);
    url->pathname = url_create_string(pathname);
    url->search = url_create_string(query ? query : "");
    url->hash = url_create_string(hash ? hash : "");
    url->protocol = url_create_string("");
    url->origin = url_create_string("");
    url->host = url_create_string("");
    url->hostname = url_create_string("");
    url->port = url_create_string("");
    url->is_valid = true;

    mem_free(pathname);
    return url;
}

// ============================================================================
// Node.contains() (v12)
// ============================================================================

extern "C" Item dom_contains(Item elem_item, Item other_item) {
    DomNode* node = (DomNode*)dom_unwrap_element(elem_item);
    DomNode* other = (DomNode*)dom_unwrap_element(other_item);
    if (!node || !other) return (Item){.item = ITEM_FALSE};

    // a node contains itself per spec
    if (node == other) return (Item){.item = ITEM_TRUE};

    // walk up from other's parent
    DomNode* current = other->parent;
    while (current) {
        if (current == node) return (Item){.item = ITEM_TRUE};
        current = current->parent;
    }
    return (Item){.item = ITEM_FALSE};
}

// ============================================================================
// Node.isEqualNode()
// ============================================================================

static bool dom_equal_cstr(const char* left, const char* right) {
    if (left == right) return true;
    if (!left || !right) return false;
    return strcmp(left, right) == 0;
}

static bool dom_equal_children(DomElement* left, DomElement* right);

static bool dom_nodes_are_equal(DomNode* left, DomNode* right) {
    if (left == right) return true;
    if (!left || !right || left->node_type != right->node_type) return false;

    if (DomAttr* attribute = left->as_attribute()) {
        DomAttr* other = right->as_attribute();
        return dom_equal_cstr(attribute->namespace_uri, other->namespace_uri) &&
            dom_equal_cstr(attribute->local_name, other->local_name) &&
            str_eq(attribute->value, attribute->value_length, other->value, other->value_length);
    }

    if (left->is_text()) {
        DomText* left_text = left->as_text();
        DomText* right_text = right->as_text();
        return left_text->length == right_text->length &&
            (left_text->length == 0 ||
             (left_text->text && right_text->text &&
              memcmp(left_text->text, right_text->text, left_text->length) == 0));
    }

    if (left->is_comment()) {
        DomComment* left_comment = left->as_comment();
        DomComment* right_comment = right->as_comment();
        return dom_equal_cstr(left_comment->tag_name, right_comment->tag_name) &&
            left_comment->length == right_comment->length &&
            (left_comment->length == 0 ||
             (left_comment->content && right_comment->content &&
              memcmp(left_comment->content, right_comment->content,
                     left_comment->length) == 0));
    }

    if (!left->is_element()) return false;

    DomElement* left_elem = left->as_element();
    DomElement* right_elem = right->as_element();
    if (!dom_equal_cstr(left_elem->tag_name(), right_elem->tag_name())) return false;

    int left_attr_count = 0;
    const char** left_attr_names = left_elem->attribute_names(&left_attr_count);
    int right_visible_attr_count = 0;
    int right_attr_count = 0;
    const char** right_attr_names = right_elem->attribute_names(&right_attr_count);
    for (int i = 0; right_attr_names && i < right_attr_count; i++) {
        if (!dom_is_internal_attr(right_attr_names[i])) right_visible_attr_count++;
    }

    int left_visible_attr_count = 0;
    for (int i = 0; left_attr_names && i < left_attr_count; i++) {
        const char* name = left_attr_names[i];
        if (dom_is_internal_attr(name)) continue;
        left_visible_attr_count++;
        if (!right_elem->has_attribute(name)) return false;
        StrView left_value = left_elem->get_attribute_view(name);
        StrView right_value = right_elem->get_attribute_view(name);
        if ((left_value.str != nullptr) != (right_value.str != nullptr) ||
            !strview_eq(&left_value, &right_value)) return false;
    }
    if (left_visible_attr_count != right_visible_attr_count) return false;

    return dom_equal_children(left_elem, right_elem);
}

static bool dom_equal_children(DomElement* left, DomElement* right) {
    DomNode* left_child = left->first_child;
    DomNode* right_child = right->first_child;
    while (left_child && right_child) {
        if (!dom_nodes_are_equal(left_child, right_child)) return false;
        left_child = left_child->next_sibling;
        right_child = right_child->next_sibling;
    }
    return !left_child && !right_child;
}

extern "C" Item dom_is_equal_node(Item node_item, Item other_item) {
    DomNode* node = (DomNode*)dom_unwrap_element(node_item);
    DomNode* other = (DomNode*)dom_unwrap_element(other_item);
    // Node equality is structural: separately created but matching trees must
    // compare equal so editor ownership checks do not depend on wrapper identity.
    return (Item){.item = b2it(dom_nodes_are_equal(node, other))};
}

extern "C" Item dom_is_same_node(Item node_item, Item other_item) {
    DomNode* node = (DomNode*)dom_unwrap_element(node_item);
    DomNode* other = (DomNode*)dom_unwrap_element(other_item);
    return (Item){.item = b2it(node && node == other)};
}

// ============================================================================
// style.setProperty() / style.removeProperty() (v12b)
// ============================================================================

extern "C" Item dom_style_set_property_bridge(void* native_elem, Item property,
        Item value, Item priority, bool has_priority) {
    RootFrame roots(4);
    Rooted<Item> property_root(roots, property), value_root(roots, value),
        priority_root(roots, priority), style_root(roots,
            dom_get_inline_style_wrapper((DomElement*)native_elem));
    return dom_cssom_rule_decl_set_value(style_root.get(), property_root.get(),
        value_root.get(), has_priority ? priority_root.get() : ItemNull);
}

extern "C" Item dom_style_remove_property_bridge(void* native_elem, Item property) {
    RootFrame roots(2);
    Rooted<Item> property_root(roots, property), style_root(roots,
        dom_get_inline_style_wrapper((DomElement*)native_elem));
    return dom_cssom_rule_decl_remove_property(style_root.get(), property_root.get());
}


// ============================================================================
// F-1: Collection interface globals
// ----------------------------------------------------------------------------
// HTMLCollection / NodeList / RadioNodeList / HTMLFormControlsCollection /
// HTMLOptionsCollection are exposed so that:
//   - typeof HTMLCollection === 'function'
//   - HTMLCollection.prototype.{item,namedItem} exist
// In Lambda's headless runtime these are stub interface objects: calling
// them as constructors throws TypeError (per WebIDL). Real instances are
// still plain Arrays — methods on the prototype object exist for IDL
// surface conformance but are not used for actual collection access (which
// is satisfied by Array .item() and indexed access).
// ============================================================================
// [moved to lambda/js/js_dom_realm.cpp — ESO79 slice 2]



extern "C" Item dom_document_fragment_ctor(void) {
    // Both construction paths must create the same detached native node so
    // fragment insertion retains the move-children invariant.
    return dom_create_document_fragment(_js_current_document);
}

static Item dom_character_data_ctor(Item data_arg, DomNodeType node_type) {
    DomDocument* doc = _js_current_document;
    if (!doc) return ItemNull;

    RootFrame roots(2);
    Rooted<Item> data_root(roots, is_js_undefined(data_arg)
        ? js_name_item("") : js_to_string(data_arg));
    if (item_is_error(data_root.get())) return data_root.get();
    Rooted<Item> document_root(roots,
        dom_wrap_element(dom_get_or_create_doc_node(doc)));
    Item kind = {.item = i2it(node_type)};
    // constructors and Document factories must produce the same native node.
    return dom_core_create_node(document_root.get(), kind, ItemNull,
        data_root.get());
}

extern "C" Item dom_comment_ctor(Item data_arg) {
    return dom_character_data_ctor(data_arg, DOM_NODE_COMMENT);
}

extern "C" Item dom_text_ctor(Item data_arg) {
    return dom_character_data_ctor(data_arg, DOM_NODE_TEXT);
}






static bool _xpath_attr_name_matches(const char* expression, const char* attr_name) {
    if (!expression || !attr_name) return false;
    const char* marker = "starts-with(name(), \"";
    size_t marker_len = strlen(marker);
    const char* scan = expression;
    while ((scan = strstr(scan, marker)) != nullptr) {
        const char* prefix = scan + marker_len;
        const char* end = strchr(prefix, '\"');
        if (!end) break;
        size_t prefix_len = (size_t)(end - prefix);
        if (prefix_len > 0 && strncmp(attr_name, prefix, prefix_len) == 0) return true;
        scan = end + 1;
    }
    return false;
}

static bool _xpath_element_matches(Item expression_item, DomElement* elem) {
    const char* expression = fn_to_cstr(expression_item);
    if (!expression || !elem) return false;
    int attr_count = 0;
    const char** attr_names = elem->attribute_names(&attr_count);
    for (int i = 0; attr_names && i < attr_count; i++) {
        if (_xpath_attr_name_matches(expression, attr_names[i])) return true;
    }
    return false;
}

static void _xpath_collect_descendants(DomNode* node, Item expression, Item matches) {
    for (DomNode* current = node; current; current = current->next_sibling) {
        if (!current->is_element()) continue;
        DomElement* elem = current->as_element();
        if (_xpath_element_matches(expression, elem)) {
            js_array_push(matches, dom_wrap_element(elem));
        }
        if (elem->first_child) {
            _xpath_collect_descendants(elem->first_child, expression, matches);
        }
    }
}

static Item _xpath_result_iterate_next(void) {
    Item self = dom_realm_receiver();
    Item items = dom_realm_get_cstr(self, "__lambda_xpath_items");
    Item index_item = dom_realm_get_cstr(self, "__lambda_xpath_index");
    int64_t index = get_type_id(index_item) == LMD_TYPE_INT ? it2i(index_item) : 0;
    if (get_type_id(items) != LMD_TYPE_ARRAY || index >= js_array_length(items)) {
        return ItemNull;
    }
    Item match = js_elements_get_int(items, index);
    dom_realm_set_cstr(self, "__lambda_xpath_index", (Item){.item = i2it(index + 1)});
    return match;
}

static Item _xpath_expression_evaluate(Item context_node, Item /*result_type*/,
                                       Item /*existing_result*/) {
    Item self = dom_realm_receiver();
    Item expression = dom_realm_get_cstr(self, "__lambda_xpath_source");
    DomElement* root = (DomElement*)dom_unwrap_element(context_node);
    Item matches = js_array_new(0);
    if (root && root->first_child) {
        // XPath `.//*` selects descendants, not the context node itself; htmx
        // checks the context node separately before consuming this iterator.
        _xpath_collect_descendants(root->first_child, expression, matches);
    }

    Item result = js_new_object();
    dom_realm_set_cstr(result, "__lambda_xpath_items", matches);
    dom_realm_set_cstr(result, "__lambda_xpath_index", (Item){.item = i2it(0)});
    Item iterate_next = js_new_distinct_native_function(_xpath_result_iterate_next);
    js_set_function_name(iterate_next, js_string_key("iterateNext"));
    dom_realm_set_cstr(result, "iterateNext", iterate_next);
    return result;
}

static Item _xpath_evaluator_create_expression(Item expression, Item /*resolver*/) {
    Item compiled = js_new_object();
    dom_realm_set_cstr(compiled, "__lambda_xpath_source", js_to_string(expression));
    Item evaluate = js_new_distinct_native_function(_xpath_expression_evaluate);
    js_set_function_name(evaluate, js_string_key("evaluate"));
    dom_realm_set_cstr(compiled, "evaluate", evaluate);
    return compiled;
}

extern "C" Item dom_xpath_evaluator_ctor(void) {
    Item evaluator = js_new_object();
    Item create_expression = js_new_distinct_native_function(
        _xpath_evaluator_create_expression);
    js_set_function_name(create_expression, js_string_key("createExpression"));
    dom_realm_set_cstr(evaluator, "createExpression", create_expression);

    dom_realm_apply_prototype(evaluator, "XPathEvaluator");
    return evaluator;
}


static JsWebAnimationHost* js_web_animation_host(Item value) {
    if (!dom_realm_object_has_class(value, JS_CLASS_ANIMATION)) return nullptr;
    Item record = dom_realm_native_private_array_state(value, JS_CLASS_ANIMATION, 2,
        "Illegal Animation receiver");
    if (item_is_error(record)) return nullptr;
    Item holder = js_elements_get_int(record, 1);
    return get_type_id(holder) == LMD_TYPE_VMAP && holder.vmap &&
        holder.vmap->host_type == (const void*)&js_web_animation_vmap_marker
        ? (JsWebAnimationHost*)holder.vmap->host_data : nullptr;
}

static Item dom_web_animation_remember(Item value) {
    RootFrame roots(1);
    Rooted<Item> animation(roots, value);
    if (!dom_ensure_roots()) return ItemError;
    if (get_type_id(dom_web_animation_wrappers) != LMD_TYPE_ARRAY) {
        dom_web_animation_wrappers = js_array_new(0);
        dom_realm_set_prototype(dom_web_animation_wrappers, ItemNull);
    }
    int64_t reusable = -1;
    for (int64_t i = 0; i < js_array_length(dom_web_animation_wrappers); i++) {
        Item entry = js_elements_get_int(dom_web_animation_wrappers, i);
        if (entry.item == animation.get().item) return ItemNull;
        if (entry.item == ITEM_NULL) reusable = i;
    }
    // canceled slots are reused; long-lived pages retain only their peak active set.
    return reusable >= 0 ? js_elements_set_int(dom_web_animation_wrappers, reusable, animation.get())
        : js_array_push(dom_web_animation_wrappers, animation.get());
}

enum JsWebKeyframeValueKind {
    JS_WEB_KEYFRAME_STRING,
    JS_WEB_KEYFRAME_OFFSET,
    JS_WEB_KEYFRAME_COMPOSITE,
};

static CssAnimComposite js_web_animation_composite(Item value) {
    const char* text = fn_to_cstr(value);
    if (text && strcmp(text, "add") == 0) return CSS_ANIM_COMPOSITE_ADD;
    if (text && strcmp(text, "accumulate") == 0) return CSS_ANIM_COMPOSITE_ACCUMULATE;
    return CSS_ANIM_COMPOSITE_REPLACE;
}

// GetMethod is performed once: getters and custom array iterators are observable.
static Item js_web_keyframe_iterator(Item value) {
    RootFrame roots(3);
    Rooted<Item> value_root(roots, value);
    Rooted<Item> method_root(roots, dom_realm_get(
        value_root.get(), js_well_known_symbol_key(1)));
    if (item_is_error(method_root.get())) return method_root.get();
    if (is_js_undefined(method_root.get()) || method_root.get().item == ITEM_NULL)
        return make_js_undefined();
    if (!js_is_callable(method_root.get()))
        return dom_realm_throw_type_error("keyframe iterator is not callable");
    Rooted<Item> iterator_root(roots, dom_realm_call(
        method_root.get(), value_root.get(), nullptr, 0));
    if (item_is_error(iterator_root.get())) return iterator_root.get();
    return js_iterator_return_checked(iterator_root.get(), true,
        "keyframe iterator is not an object");
}

static Item js_web_keyframe_convert(Item value, JsWebKeyframeValueKind kind) {
    if (kind == JS_WEB_KEYFRAME_OFFSET) {
        if (value.item == ITEM_NULL || is_js_undefined(value)) return ItemNull;
        Item number = js_to_number(value);
        if (item_is_error(number)) return number;
        double offset = get_type_id(number) == LMD_TYPE_FLOAT ? it2d(number)
            : (double)it2i(number);
        return isfinite(offset) ? number
            : dom_realm_throw_type_error("keyframe offset must be finite");
    }
    Item text = js_to_string(value);
    if (item_is_error(text)) return text;
    if (kind == JS_WEB_KEYFRAME_COMPOSITE) {
        const char* name = fn_to_cstr(text);
        if (!name || (strcmp(name, "auto") && strcmp(name, "replace") &&
                strcmp(name, "add") && strcmp(name, "accumulate")))
            return dom_realm_throw_type_error("invalid keyframe composite");
    }
    return text;
}

// Indexed dictionaries accept scalar values or iterables; primitive strings
// remain one CSS value. Convert each yield before advancing its iterator.
static Item js_web_keyframe_values(Item value, bool allow_list,
                                   JsWebKeyframeValueKind kind) {
    RootFrame roots(4);
    Rooted<Item> value_root(roots, value);
    Rooted<Item> iterator_root(roots, make_js_undefined());
    Rooted<Item> result_root(roots, js_array_new(0));
    Rooted<Item> current_root(roots, ItemNull);
    if (allow_list && js_is_object_value(value_root.get())) {
        iterator_root.set(js_web_keyframe_iterator(value_root.get()));
        if (item_is_error(iterator_root.get())) return iterator_root.get();
    }
    bool sequence = !is_js_undefined(iterator_root.get());
    do {
        current_root.set(sequence ? js_iterator_step(iterator_root.get())
            : value_root.get());
        if (item_is_error(current_root.get())) return current_root.get();
        if (sequence && current_root.get().item == JS_ITER_DONE_SENTINEL) break;
        current_root.set(js_web_keyframe_convert(current_root.get(), kind));
        if (item_is_error(current_root.get())) return current_root.get();
        js_array_push_item_direct(result_root.get().array, current_root.get());
    } while (sequence);
    return result_root.get();
}

struct JsWebKeyframeStop {
    CssKeyframeStop stop;
    double specified_offset;
    double computed_offset;
    char* easing;
    int property_capacity;
};

struct JsWebKeyframeBuilder {
    Pool* pool;
    JsWebKeyframeStop* stops;
    int count;
    int capacity;
};

static JsWebKeyframeStop* js_web_keyframe_add_stop(JsWebKeyframeBuilder* builder,
                                                 double computed_offset,
                                                 bool merge) {
    int index = builder->count;
    if (merge) {
        index = 0;
        while (index < builder->count &&
                builder->stops[index].computed_offset < computed_offset) index++;
        if (index < builder->count &&
                builder->stops[index].computed_offset == computed_offset)
            return &builder->stops[index];
    }
    if (!lam::pool_grow_array(builder->pool, &builder->stops,
            &builder->capacity, builder->count + 1, 8)) return nullptr;
    memmove(builder->stops + index + 1, builder->stops + index,
        (size_t)(builder->count - index) * sizeof(JsWebKeyframeStop));
    JsWebKeyframeStop* stop = &builder->stops[index];
    *stop = {};
    stop->specified_offset = NAN;
    stop->computed_offset = computed_offset;
    builder->count++;
    return stop;
}

static bool js_web_keyframe_add_property(JsWebKeyframeBuilder* builder,
                                        JsWebKeyframeStop* stop,
                                        CssPropertyCode property,
                                        Item text) {
    CssAnimatedProp parsed;
    if (!css_animation_parse_property_value(property, fn_to_cstr(text),
            &parsed, builder->pool)) return true;
    CssAnimatedProp* properties = stop->stop.properties;
    if (!lam::pool_grow_array(builder->pool, &properties,
            &stop->property_capacity, stop->stop.property_count + 1, 4)) return false;
    stop->stop.properties = lam::own_arr(properties);
    properties[stop->stop.property_count++] = parsed;
    return true;
}

static int js_web_keyframe_compare_names(const void* a, const void* b) {
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

// Copy eligible enumerable names before calling getters: GC may relocate the
// source name array, and Web Animations reads supported properties in name order.
static Item js_web_keyframe_property_names(Item frame, Pool* pool,
                                           char*** out, int* out_count) {
    RootFrame roots(2);
    Rooted<Item> frame_root(roots, frame);
    Rooted<Item> names_root(roots, js_object_keys(frame_root.get()));
    if (item_is_error(names_root.get())) return names_root.get();
    int count = (int)js_array_length(names_root.get());
    char** names = nullptr;
    int capacity = 0;
    *out_count = 0;
    for (int index = 0; index < count; index++) {
        const char* name = fn_to_cstr(js_elements_get_int(names_root.get(), index));
        if (!name || !strcmp(name, "offset") || !strcmp(name, "easing") ||
                !strcmp(name, "composite")) continue;
        char css_name[128];
        dom_style_camel_to_css_prop(name, css_name, sizeof(css_name));
        // property eligibility uses the parser's normalized animation track.
        const CssPropertyRuntimeMetadata* metadata = css_property_runtime_metadata(
            css_animation_property_target(css_property_code_from_name(css_name)));
        if (!metadata || metadata->animation_type == ANIM_VAL_NONE) continue;
        if (!lam::pool_grow_array(pool, &names, &capacity, *out_count + 1, 8))
            return ItemError;
        names[*out_count] = pool_strdup(pool, name);
        if (!names[*out_count]) return ItemError;
        (*out_count)++;
    }
    if (*out_count > 1) qsort(names, (size_t)*out_count, sizeof(*names),
        js_web_keyframe_compare_names);
    *out = names;
    return ItemNull;
}

static Item js_web_animation_parse_keyframes(DomDocument* document,
                                             Item keyframes_item,
                                             CssKeyframes** out) {
    *out = nullptr;
    if (!document) return ItemNull;
    Pool* pool = document->document_pool;
    if (!css_property_system_init(pool)) return ItemError;
    JsWebKeyframeBuilder builder = {pool, nullptr, 0, 0};
    RootFrame roots(7);
    Rooted<Item> input_root(roots, keyframes_item);
    Rooted<Item> iterator_root(roots, make_js_undefined());
    Rooted<Item> frame_root(roots, ItemNull);
    Rooted<Item> value_root(roots, ItemNull);
    Rooted<Item> offsets_root(roots, ItemNull);
    Rooted<Item> easings_root(roots, ItemNull);
    Rooted<Item> composites_root(roots, ItemNull);
    if (!is_js_undefined(input_root.get()) && input_root.get().item != ITEM_NULL) {
        if (!js_is_object_value(input_root.get()))
            return dom_realm_throw_type_error("keyframes must be an object");
        iterator_root.set(js_web_keyframe_iterator(input_root.get()));
        if (item_is_error(iterator_root.get())) return iterator_root.get();
    }
    bool sequence = !is_js_undefined(iterator_root.get());
    bool empty = is_js_undefined(input_root.get()) || input_root.get().item == ITEM_NULL;
    while (!empty) {
        frame_root.set(sequence ? js_iterator_step(iterator_root.get()) : input_root.get());
        if (item_is_error(frame_root.get())) return frame_root.get();
        if (sequence && frame_root.get().item == JS_ITER_DONE_SENTINEL) break;
        bool null_frame = is_js_undefined(frame_root.get()) || frame_root.get().item == ITEM_NULL;
        if (!null_frame && !js_is_object_value(frame_root.get()))
            return dom_realm_throw_type_error("keyframe must be an object");
        // WebIDL dictionary conversion reads these members before CSS properties.
        const struct {
            const char* name;
            JsWebKeyframeValueKind kind;
            const char* initial;
        } members[] = {{"composite", JS_WEB_KEYFRAME_COMPOSITE, "auto"},
            {"easing", JS_WEB_KEYFRAME_STRING, "linear"},
            {"offset", JS_WEB_KEYFRAME_OFFSET, nullptr}};
        Rooted<Item>* converted[] = {&composites_root, &easings_root, &offsets_root};
        for (int index = 0; index < 3; index++) {
            value_root.set(null_frame ? make_js_undefined()
                : dom_realm_get_cstr(frame_root.get(), members[index].name));
            if (!item_is_error(value_root.get())) {
                if (is_js_undefined(value_root.get())) value_root.set(
                    members[index].initial ? js_string_key(members[index].initial) : ItemNull);
                value_root.set(js_web_keyframe_values(value_root.get(), !sequence,
                    members[index].kind));
            }
            if (item_is_error(value_root.get())) return value_root.get();
            converted[index]->set(value_root.get());
        }
        JsWebKeyframeStop* sequence_stop = sequence
            ? js_web_keyframe_add_stop(&builder, NAN, false) : nullptr;
        if (sequence && !sequence_stop) return ItemError;
        char** names = nullptr;
        int name_count = 0;
        value_root.set(null_frame ? ItemNull : js_web_keyframe_property_names(
            frame_root.get(), pool, &names, &name_count));
        if (item_is_error(value_root.get())) return value_root.get();
        for (int index = 0; index < name_count; index++) {
            char css_name[128];
            dom_style_camel_to_css_prop(names[index], css_name, sizeof(css_name));
            CssPropertyCode property = css_property_code_from_name(css_name);
            value_root.set(dom_realm_get(frame_root.get(), js_string_key(names[index])));
            if (!item_is_error(value_root.get())) value_root.set(js_web_keyframe_values(
                value_root.get(), !sequence, JS_WEB_KEYFRAME_STRING));
            if (item_is_error(value_root.get())) return value_root.get();
            int count = (int)js_array_length(value_root.get());
            for (int value_index = 0; value_index < count; value_index++) {
                double offset = count > 1 ? (double)value_index / (count - 1) : 1.0;
                JsWebKeyframeStop* stop = sequence ? sequence_stop
                    : js_web_keyframe_add_stop(&builder, offset, true);
                if (!stop || !js_web_keyframe_add_property(&builder, stop, property,
                        js_elements_get_int(value_root.get(), value_index))) return ItemError;
            }
        }
        for (int index = 0; index < name_count; index++) pool_free(pool, names[index]);
        pool_free(pool, names);
        int first = sequence ? builder.count - 1 : 0;
        int offset_count = (int)js_array_length(offsets_root.get());
        int easing_count = (int)js_array_length(easings_root.get());
        int composite_count = (int)js_array_length(composites_root.get());
        for (int index = first; index < builder.count; index++) {
            JsWebKeyframeStop* stop = &builder.stops[index];
            int member_index = sequence ? 0 : index;
            if (member_index < offset_count) {
                Item offset = js_elements_get_int(offsets_root.get(), member_index);
                if (offset.item != ITEM_NULL) stop->specified_offset =
                    get_type_id(offset) == LMD_TYPE_FLOAT ? it2d(offset) : (double)it2i(offset);
            }
            if (easing_count) {
                stop->easing = pool_strdup(pool, fn_to_cstr(js_elements_get_int(
                    easings_root.get(), member_index % easing_count)));
                if (!stop->easing) return ItemError;
            }
            CssAnimComposite composite = composite_count ? js_web_animation_composite(
                js_elements_get_int(composites_root.get(), member_index % composite_count))
                : CSS_ANIM_COMPOSITE_REPLACE;
            for (int property_index = 0; property_index < stop->stop.property_count;
                    property_index++) stop->stop.properties[property_index].composite = composite;
        }
        if (!sequence) break;
    }
    double previous_offset = -1.0;
    for (int index = 0; index < builder.count; index++) {
        JsWebKeyframeStop* stop = &builder.stops[index];
        double offset = stop->specified_offset;
        if (!isnan(offset)) {
            if (offset < 0.0 || offset > 1.0 || offset < previous_offset)
                return dom_realm_throw_type_error("keyframe offsets must increase within [0, 1]");
            previous_offset = offset;
        }
        stop->computed_offset = offset;
    }
    if (builder.count > 1 && isnan(builder.stops[0].computed_offset))
        builder.stops[0].computed_offset = 0.0;
    if (builder.count && isnan(builder.stops[builder.count - 1].computed_offset))
        builder.stops[builder.count - 1].computed_offset = 1.0;
    for (int first = 0; first + 1 < builder.count;) {
        int last = first + 1;
        while (last < builder.count && isnan(builder.stops[last].computed_offset)) last++;
        double start = builder.stops[first].computed_offset;
        double end = builder.stops[last].computed_offset;
        for (int index = first + 1; index < last; index++)
            builder.stops[index].computed_offset = start + (end - start) *
                (double)(index - first) / (last - first);
        first = last;
    }
    CssKeyframes* keyframes = (CssKeyframes*)pool_calloc(pool, sizeof(CssKeyframes));
    if (!keyframes) return ItemError;
    keyframes->name = lam::up("web-animation");
    keyframes->stop_count = builder.count;
    if (builder.count) {
        keyframes->stops = lam::own_arr((CssKeyframeStop*)pool_calloc(pool,
            sizeof(CssKeyframeStop) * (size_t)builder.count));
        if (!keyframes->stops) return ItemError;
    }
    for (int index = 0; index < builder.count; index++) {
        JsWebKeyframeStop* stop = &builder.stops[index];
        TimingFunction timing;
        if (!css_animation_parse_timing_function_text(stop->easing ? stop->easing : "linear", &timing, pool))
            return dom_realm_throw_type_error("invalid keyframe easing");
        if (timing.type != TIMING_LINEAR) {
            stop->stop.timing = lam::own((TimingFunction*)pool_alloc(pool, sizeof(TimingFunction)));
            if (!stop->stop.timing) return ItemError;
            *stop->stop.timing = timing;
        }
        stop->stop.offset = (float)stop->computed_offset;
        keyframes->stops[index] = stop->stop;
        pool_free(pool, stop->easing);
    }
    // Indexed easing lists can exceed the merged frame count; validate the tail.
    if (!sequence && !empty) {
        int count = (int)js_array_length(easings_root.get());
        for (int index = builder.count; index < count; index++) {
            TimingFunction timing;
            if (!css_animation_parse_timing_function_text(fn_to_cstr(
                    js_elements_get_int(easings_root.get(), index)), &timing, pool))
                return dom_realm_throw_type_error("invalid keyframe easing");
        }
    }
    pool_free(pool, builder.stops);
    *out = keyframes;
    return ItemNull;
}

static Item js_web_animation_pause(void) {
    JsWebAnimationHost* host = js_web_animation_host(dom_realm_receiver());
    if (!host || !host->state)
        return dom_realm_throw_type_error("Animation.pause requires an Animation receiver");
    dom_engine_web_animation_pause(host->state);
    return make_js_undefined();
}

static Item js_web_animation_play(void) {
    RootFrame roots(1);
    Rooted<Item> receiver(roots, dom_realm_receiver());
    JsWebAnimationHost* host = js_web_animation_host(receiver.get());
    if (!host || !host->state)
        return dom_realm_throw_type_error("Animation.play requires an Animation receiver");
    JS_RETURN_IF_ERROR(dom_web_animation_remember(receiver.get()));
    dom_engine_web_animation_play(host->state);
    return make_js_undefined();
}

static Item js_web_animation_reverse(void) {
    // The headless layout runner samples currentTime explicitly; reversing an
    // unplayed animation changes its playback direction without changing the
    // sampled time, but must still return the Animation object.
    return dom_realm_receiver();
}

static Item js_web_animation_current_time_get(void) {
    JsWebAnimationHost* host = js_web_animation_host(dom_realm_receiver());
    return host && host->state && host->state->current_time_resolved
        ? js_make_number(dom_engine_web_animation_current_time(host->state)) : ItemNull;
}

static Item js_web_animation_current_time_set(Item value) {
    RootFrame roots(3);
    Rooted<Item> receiver_root(roots, dom_realm_receiver());
    Rooted<Item> value_root(roots, value);
    Rooted<Item> numeric_root(roots, ItemNull);
    JsWebAnimationHost* host = js_web_animation_host(receiver_root.get());
    if (host && host->state) {
        if (value_root.get().item == ITEM_NULL) {
            if (host->state->current_time_resolved)
                return dom_realm_throw_type_error("cannot unset a resolved animation currentTime");
            return ItemNull;
        }
        numeric_root.set(js_to_number(value_root.get()));
        if (item_is_error(numeric_root.get())) return numeric_root.get();
        Item numeric = numeric_root.get();
        TypeId type = get_type_id(numeric);
        double current_time = 0.0;
        if (type == LMD_TYPE_FLOAT) current_time = it2d(numeric);
        else if (type == LMD_TYPE_INT || type == LMD_TYPE_INT64) {
            current_time = (double)it2i(numeric);
        }
        dom_engine_web_animation_seek(host->state, current_time);
        JS_RETURN_IF_ERROR(dom_web_animation_remember(receiver_root.get()));
        log_debug("web-anim: currentTime set to %.1fms", current_time);
    }
    return value_root.get();
}

extern "C" Item dom_web_animation_cancel(void) {
    RootFrame roots(1);
    Rooted<Item> receiver_root(roots, dom_realm_receiver());
    JsWebAnimationHost* host = js_web_animation_host(receiver_root.get());
    if (!host || !host->state)
        return dom_realm_throw_type_error("Animation.cancel requires an Animation receiver");
    dom_engine_web_animation_cancel(host->state);
    for (int64_t i = 0; i < js_array_length(dom_web_animation_wrappers); i++)
        if (js_elements_get_int(dom_web_animation_wrappers, i).item == receiver_root.get().item)
            JS_RETURN_IF_ERROR(js_elements_set_int(dom_web_animation_wrappers, i, ItemNull));
    return make_js_undefined();
}

static Item js_web_animation_timing_number(Item input, double* result) {
    JS_RETURN_IF_ERROR(input);
    if (is_js_undefined(input)) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> value(roots, input);
    value.set(js_to_number(value.get()));
    JS_RETURN_IF_ERROR(value.get());
    *result = get_type_id(value.get()) == LMD_TYPE_FLOAT ? it2d(value.get()) : (double)it2i(value.get());
    return ItemNull;
}

static Item js_web_animation_parse_timing_options(Item options,
                                                  CssWebAnimationTiming* timing, Pool* pool) {
    *timing = {};
    timing->iterations = 1.0;
    timing->easing.type = TIMING_LINEAR;
    RootFrame roots(2);
    Rooted<Item> options_root(roots, options);
    Rooted<Item> value_root(roots, ItemNull);
    bool dictionary = js_is_object_value(options_root.get());
    if (dictionary) {
        JS_RETURN_IF_ERROR(js_web_animation_timing_number(
            dom_realm_get_cstr(options_root.get(), "delay"), &timing->delay_ms));
        if (!isfinite(timing->delay_ms)) return dom_realm_throw_type_error("invalid animation delay");
    }
    value_root.set(dictionary ? dom_realm_get_cstr(options_root.get(), "duration")
        : options_root.get());
    JS_RETURN_IF_ERROR(value_root.get());
    if (get_type_id(value_root.get()) != LMD_TYPE_STRING || strcmp(fn_to_cstr(value_root.get()), "auto")) {
        JS_RETURN_IF_ERROR(js_web_animation_timing_number(value_root.get(), &timing->duration_ms));
        if (isnan(timing->duration_ms) || timing->duration_ms < 0.0)
            return dom_realm_throw_type_error("invalid animation duration");
    }
    if (dictionary) {
        value_root.set(dom_realm_get_cstr(options_root.get(), "easing"));
        if (item_is_error(value_root.get())) return value_root.get();
        if (!is_js_undefined(value_root.get())) {
            value_root.set(js_to_string(value_root.get()));
            if (item_is_error(value_root.get())) return value_root.get();
            if (!css_animation_parse_timing_function_text(fn_to_cstr(value_root.get()), &timing->easing, pool))
                return dom_realm_throw_type_error("invalid animation easing");
        }
        value_root.set(dom_realm_get_cstr(options_root.get(), "fill"));
        JS_RETURN_IF_ERROR(value_root.get());
        if (!is_js_undefined(value_root.get())) {
            value_root.set(js_to_string(value_root.get()));
            JS_RETURN_IF_ERROR(value_root.get());
            const char* fill = fn_to_cstr(value_root.get());
            if (!strcmp(fill, "forwards")) timing->fill = ANIM_FILL_FORWARDS;
            else if (!strcmp(fill, "backwards")) timing->fill = ANIM_FILL_BACKWARDS;
            else if (!strcmp(fill, "both")) timing->fill = ANIM_FILL_BOTH;
            else if (strcmp(fill, "none") && strcmp(fill, "auto"))
                return dom_realm_throw_type_error("invalid animation fill");
        }
        JS_RETURN_IF_ERROR(js_web_animation_timing_number(
            dom_realm_get_cstr(options_root.get(), "iterations"), &timing->iterations));
        if (isnan(timing->iterations) || timing->iterations < 0.0)
            return dom_realm_throw_type_error("invalid animation iterations");
    }
    return ItemNull;
}

// Element.animate and new Animation(effect) share one state builder; the latter
// consumes the document-owned snapshot already converted by KeyframeEffect.
static Item js_web_animation_create(DomElement* element, Item keyframes_item,
                                    Item options_item,
                                    JsWebKeyframeEffectHost* snapshot = nullptr) {
    if (!element || !element->doc) return ItemNull;
    RootFrame roots(7);
    Rooted<Item> keyframes_root(roots, keyframes_item);
    Rooted<Item> options_root(roots, options_item);
    CssKeyframes* keyframes = snapshot ? snapshot->keyframes : nullptr;
    CssWebAnimationTiming timing = snapshot ? snapshot->timing : CssWebAnimationTiming{};
    if (!snapshot) {
        Item parsed = js_web_animation_parse_timing_options(options_root.get(),
            &timing, element->doc->document_pool);
        if (item_is_error(parsed)) return parsed;
        parsed = js_web_animation_parse_keyframes(element->doc, keyframes_root.get(), &keyframes);
        if (item_is_error(parsed)) return parsed;
    }
    if (!keyframes) return ItemNull;

    CssWebAnimationState* state = dom_engine_web_animation_create(
        element, keyframes, &timing, element->doc->document_pool);
    if (!state) return ItemNull;

    JsWebAnimationHost* host = (JsWebAnimationHost*)pool_calloc(
        element->doc->document_pool, sizeof(JsWebAnimationHost));
    if (!host) return ItemNull;
    host->state = state;
    host->sequence = ++js_runtime_state.dom.web_animation_sequence;

    Rooted<Item> holder_root(roots, vmap_new());
    if (get_type_id(holder_root.get()) != LMD_TYPE_VMAP || !holder_root.get().vmap) {
        return ItemNull;
    }
    holder_root.get().vmap->host_type = (const void*)&js_web_animation_vmap_marker;
    holder_root.get().vmap->host_data = host;
    if (!dom_ensure_roots()) return ItemError;
    if (!dom_web_animation_private_name.item || dom_web_animation_private_name.item == ITEM_NULL) {
        NameRef key = name_pool_create_unique_private(context->name_pool, {"#WebAnimation", 13});
        if (!key) return ItemError;
        dom_web_animation_private_name = (Item){.item = s2it(key)};
    }
    Rooted<Item> owner_root(roots, dom_wrap_element(element));
    Rooted<Item> record_root(roots, js_array_new(0));
    dom_realm_set_prototype(record_root.get(), ItemNull);
    js_array_push(record_root.get(), owner_root.get());
    js_array_push(record_root.get(), holder_root.get());
    // the private owner edge keeps the document pool alive even after cancel removes the registry root.
    Rooted<Item> animation_root(roots, dom_realm_native_private_array_object(JS_CLASS_ANIMATION,
        dom_web_animation_private_name, record_root.get(), ItemNull));
    JS_RETURN_IF_ERROR(animation_root.get());
    dom_realm_set_native(animation_root.get(), js_string_key("pause"),
                      js_web_animation_pause);
    dom_realm_set_native(animation_root.get(), js_string_key("play"),
                      js_web_animation_play);
    dom_realm_set_native(animation_root.get(), js_string_key("reverse"),
                      js_web_animation_reverse);
    dom_realm_install_accessor(animation_root.get(), js_string_key("currentTime"),
        dom_realm_new_function(js_web_animation_current_time_get),
        dom_realm_new_function(js_web_animation_current_time_set),
        JSPD_NON_ENUMERABLE);
    // Animation.ready is settled at creation. Resolve with an inert value:
    // Promise.resolve(animation) would observe a page-defined Object.prototype
    // `then` getter, unlike the internal ready promise in Web Animations.
    dom_realm_set_cstr(animation_root.get(), "ready",
                    dom_realm_promise_resolve(make_js_undefined()));
    dom_realm_apply_prototype(animation_root.get(), "Animation");
    JS_RETURN_IF_ERROR(dom_web_animation_remember(animation_root.get()));
    // Construction alone leaves an Animation idle. Element.animate starts it.
    if (!snapshot) dom_engine_web_animation_play(state);
    return animation_root.get();
}

struct JsWebAnimationMatch { int64_t slot; uint64_t sequence; };
static int dom_web_animation_match_order(const void* left, const void* right) {
    uint64_t a = ((const JsWebAnimationMatch*)left)->sequence;
    uint64_t b = ((const JsWebAnimationMatch*)right)->sequence;
    return a < b ? -1 : a > b ? 1 : 0;
}

extern "C" Item dom_element_get_animations(Item options) {
    RootFrame roots(4);
    Rooted<Item> receiver(roots, dom_realm_receiver()), opts(roots, options);
    DomElement* element = dom_is_element(receiver.get()) ? dom_op_element(receiver.get()) : nullptr;
    if (!element) return dom_realm_throw_type_error("getAnimations requires an Element receiver");
    Rooted<Item> value(roots, ItemNull), result(roots, ItemNull);
    bool subtree = false;
    if (opts.get().item != ITEM_NULL && get_type_id(opts.get()) != LMD_TYPE_UNDEFINED) {
        value.set(dom_realm_get_cstr(opts.get(), "subtree"));
        JS_RETURN_IF_ERROR(value.get());
        subtree = js_is_truthy(value.get());
    }
    result.set(js_array_new(0));
    if (get_type_id(dom_web_animation_wrappers) != LMD_TYPE_ARRAY) return result.get();
    int64_t count = js_array_length(dom_web_animation_wrappers), matched = 0;
    lam::Temp<JsWebAnimationMatch> matches = lam::temp_array<JsWebAnimationMatch>((size_t)count, MEM_CAT_TEMP);
    if (count && !matches) return ItemError;
    for (int64_t i = 0; i < count; i++) {
        value.set(js_elements_get_int(dom_web_animation_wrappers, i));
        JsWebAnimationHost* host = js_web_animation_host(value.get());
        if (!host || !dom_engine_web_animation_is_relevant(host->state)) continue;
        DomElement* target = host->state->element;
        if (target == element || (subtree && dom_subtree_contains_node(element, target)))
            matches.get()[matched++] = {i, host->sequence};
    }
    // holes from canceled effects must not reorder a later effect ahead of an older one.
    if (matched > 1) qsort(matches.get(), (size_t)matched, sizeof(JsWebAnimationMatch), dom_web_animation_match_order);
    for (int64_t i = 0; i < matched; i++)
        JS_RETURN_IF_ERROR(js_array_push(result.get(), js_elements_get_int(dom_web_animation_wrappers, matches.get()[i].slot)));
    return result.get();
}

extern "C" Item dom_element_animate(Item keyframes_item, Item options_item) {
    return js_web_animation_create(
        (DomElement*)dom_unwrap_element(dom_realm_receiver()),
        keyframes_item, options_item);
}

extern "C" Item dom_keyframe_effect_ctor(Item target, Item keyframes,
                                           Item options) {
    RootFrame roots(5);
    Rooted<Item> target_root(roots, target);
    Rooted<Item> keyframes_root(roots, keyframes);
    Rooted<Item> options_root(roots, options);
    DomElement* element = (DomElement*)dom_unwrap_element(target_root.get());
    DomDocument* document = element ? element->doc : _js_current_document;
    if (!document) return ItemNull;
    JsWebKeyframeEffectHost* host = (JsWebKeyframeEffectHost*)pool_calloc(
        document->document_pool, sizeof(JsWebKeyframeEffectHost));
    if (!host) return ItemError;
    Item parsed = js_web_animation_parse_timing_options(options_root.get(),
        &host->timing, document->document_pool);
    if (item_is_error(parsed)) return parsed;
    parsed = js_web_animation_parse_keyframes(document, keyframes_root.get(), &host->keyframes);
    if (item_is_error(parsed)) return parsed;
    Rooted<Item> holder_root(roots, vmap_new());
    if (get_type_id(holder_root.get()) != LMD_TYPE_VMAP) return ItemError;
    holder_root.get().vmap->host_type = (const void*)&js_web_keyframe_effect_vmap_marker;
    holder_root.get().vmap->host_data = host;
    Rooted<Item> effect_root(roots, js_new_object());
    dom_realm_set_cstr(effect_root.get(), "__lambda_keyframe_effect_target", target_root.get());
    dom_realm_set_cstr(effect_root.get(), "__lambda_keyframe_effect_keyframes", holder_root.get());
    dom_realm_apply_prototype(effect_root.get(), "KeyframeEffect");
    return effect_root.get();
}

extern "C" Item dom_animation_ctor(Item effect) {
    RootFrame roots(3);
    Rooted<Item> effect_root(roots, effect);
    Rooted<Item> target_root(roots, dom_realm_get_cstr(
        effect_root.get(), "__lambda_keyframe_effect_target"));
    if (item_is_error(target_root.get())) return target_root.get();
    Rooted<Item> holder_root(roots, dom_realm_get_cstr(
        effect_root.get(), "__lambda_keyframe_effect_keyframes"));
    if (item_is_error(holder_root.get())) return holder_root.get();
    Item holder = holder_root.get();
    if (get_type_id(holder) != LMD_TYPE_VMAP || !holder.vmap ||
            holder.vmap->host_type != (const void*)&js_web_keyframe_effect_vmap_marker)
        return ItemNull;
    return js_web_animation_create(
        (DomElement*)dom_unwrap_element(target_root.get()), ItemNull, ItemNull,
        (JsWebKeyframeEffectHost*)holder.vmap->host_data);
}


// ----------------------------------------------------------------------------
// F-5: Option constructor — `new Option(text, value, defaultSelected, selected)`
// ----------------------------------------------------------------------------
extern "C" Item dom_option_ctor(Item text_arg, Item value_arg, Item def_sel_arg, Item sel_arg) {
    DomDocument* doc = _js_current_document;
    if (!doc || !doc->input) return ItemNull;
    MarkBuilder builder(doc->input);
    Item nat_item = builder.element("option").final();
    Element* nat = nat_item.element;
    DomElement* opt = dom_element_create(doc, "option", nat);
    if (!opt) return ItemNull;
    // text → option's text content (single text child).
    if (text_arg.item != ITEM_NULL && !is_js_undefined(text_arg)) {
        const char* t = fn_to_cstr(text_arg);
        if (t && *t) {
            DomText* tn = DomText::create_copy(t, strlen(t), opt);
            if (tn) {
                tn->parent = lam::up(opt);
                opt->first_child = lam::own(tn);
                opt->last_child = lam::up(tn);
            }
        }
    }
    // value attr — only set if value_arg is provided AND not undefined.
    if (value_arg.item != ITEM_NULL && !is_js_undefined(value_arg)) {
        const char* v = fn_to_cstr(value_arg);
        opt->set_attribute("value", v ? v : "");
    }
    // defaultSelected → `selected` content attribute.
    if (def_sel_arg.item != ITEM_NULL && !is_js_undefined(def_sel_arg) &&
        js_is_truthy(def_sel_arg)) {
        opt->set_attribute("selected", "");
    }
    // selected → live selectedness flag.
    if (sel_arg.item != ITEM_NULL && !is_js_undefined(sel_arg)) {
        _set_selectedness(opt, js_is_truthy(sel_arg));
    }
    return dom_wrap_element(opt);
}

extern "C" void dom_collections_release_context(void) {
    // Owner-backed VArrays retain their owners through precise GC edges and
    // need no realm-global issued-collection registry to release.
}

static void dom_destroy_context_state(void* capsule, bool has_entries,
                                         const char* label) {
    if (!capsule) return;
    // All weak homes and native pins are removed before heap destruction.
    if (has_entries) log_error("%s: context destroyed before roots were released", label);
    mem_free(capsule);
}

extern "C" void dom_foreign_documents_release_context(void) {
    reset_pending_iframe_loads();
    reset_foreign_document_cache();
}

#undef dom_foreign_document_rt_state
#undef s_foreign_doc_cache
#undef s_foreign_doc_cache_count
#undef s_iframe_cache
#undef s_iframe_cache_count
#undef s_pending_iframe_loads
#undef s_pending_iframe_refs
#undef s_pending_iframe_docs
#undef s_pending_iframe_load_count
#undef s_pending_images
#undef s_pending_image_load_count
#undef s_iframe_load_drain_scheduled

static void dom_foreign_document_capsule_destroy(void* capsule) {
    JsDomForeignDocumentRuntimeState* state =
        (JsDomForeignDocumentRuntimeState*)capsule;
    dom_destroy_context_state(capsule,
        state->foreign_doc_cache_count ||
        state->iframe_cache_count || state->pending_iframe_load_count ||
        state->pending_image_load_count || state->pending_load_documents,
        "js-dom-foreign-document");
}
