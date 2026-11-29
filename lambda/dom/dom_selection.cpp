/**
 * dom_selection.cpp — JS bindings for DOM Range / Selection
 *
 * Wraps radiant/dom_range.{hpp,cpp} primitives as JS host objects and
 * routes document.createRange(), document.getSelection(), and the global
 * getSelection() through them.
 *
 * Per-Range / per-Selection state is stored in flat pools indexed by a
 * hidden "__range_id" / "__sel_id" property on the JS object. Methods
 * recover the receiver via dom_realm_receiver() and look up native state.
 *
 * The selection / live-range list lives on the document's StateStore-backed
 * DocState projection. In headless JS mode that may be NULL on entry, so
 * we lazily create the document StateStore on first use.
 */

#include "dom_selection.h"
#include "dom_core.h"
#include "realm/dom_realm.h"
#include "dom_engine.h"
#include "dom_host_engine.h"
#include "dom.h"
#include "dom_events.h"
#include "../js/js_props.h"
#include "../js/js_runtime.h"
#include "../js/js_runtime_state.hpp"
#include "lambda/lambda.h"
#include "../lambda-data.hpp"
#include "../lambda.hpp"
#include "../runtime/heap_api.h"
#include "../runtime/transpiler.hpp"
#include "../jube/jube_registry.h"
#include "../jube/jube_interface.h"
#include "lambda/input/css/dom_node.hpp"
#include "lambda/input/css/dom_element.hpp"
#include "lambda/input/css/dom_lifecycle.hpp"
#include "lib/arraylist.h"
#include "lib/log.h"
#include "lib/memtrack.h"

#include "radiant/event.hpp"
#include "radiant/view.hpp"
#include <cstring>
#include <cstdlib>
#include <cstdio>

extern __thread EvalContext* context;
extern "C" void* dom_current_active_text_control(void);
extern "C" bool dom_doc_has_browsing_context(void* doc);


// ============================================================================
// Helpers
// ============================================================================

#define make_undef make_js_undefined
#define make_bool(v) ((Item){.item = b2it((v) ? 1 : 0)})
#define make_int(v) ((Item){.item = i2it(v)})


#define make_str make_string_item
#define make_key make_string_item

static bool js_doc_runtime_enter_if_needed(DomDocument* doc) {
    if (!doc) return false;
    if (!doc->js.runtime) {
        if (!context) return false;
        dom_set_document(doc);
        return true;
    }
    Runtime* runtime = doc->js.runtime;
    EvalContext* runtime_ctx = runtime_get_eval_context(runtime);
    if (!runtime_ctx || !runtime_heap(runtime) || !runtime_name_pool(runtime)) return false;
    if (!runtime_context_bind_retained(runtime, runtime_ctx)) return false;
    if (js_runtime_state_for(runtime_ctx) && !js_runtime_state_init(runtime_ctx)) return false;
    dom_set_document(doc);
    return true;
}

static int item_to_int(Item v) {
    TypeId t = get_type_id(v);
    if (t == LMD_TYPE_INT) return (int)it2i(v);
    // JIT offsets can be inline floats or boxed wide numerics; the canonical
    // conversion respects both representations instead of forging a pointer.
    if (t == LMD_TYPE_INT64 || t == LMD_TYPE_FLOAT)
        return (int)it2d(v);
    return 0;
}

static uint32_t selection_text_offset_from_item(DomNode* node, Item value) {
    int offset = item_to_int(value);
    if (!node || !node->is_text()) {
        return offset < 0 ? 0 : (uint32_t)offset;
    }
    uint32_t length = dom_node_boundary_length(node);
    if (offset < 0) return 0;
    if ((uint32_t)offset > length) return length;
    return (uint32_t)offset;
}

static bool item_to_bool(Item v) {
    TypeId t = get_type_id(v);
    if (t == LMD_TYPE_BOOL) return (v.item & 0xFF) != 0;
    if (t == LMD_TYPE_NULL || t == LMD_TYPE_UNDEFINED) return false;
    if (t == LMD_TYPE_INT) return it2i(v) != 0;
    return true;
}

static Item throw_dom_exception(const char* name, const char* msg) {
    return dom_raise_named(name, msg);   // realm-aware: throws, or answers ItemError
}

// Translate dom_range exception strings (e.g. "InvalidNodeTypeError",
// "IndexSizeError", "WrongDocumentError", "HierarchyRequestError",
// "InvalidStateError") into a JS DOMException-like throw.
JS_FORWARD_STATIC_ITEM(throw_from_dom_exc, (const char* exc, const char* fallback_msg), throw_dom_exception, (exc ? exc : "InvalidStateError", fallback_msg ? fallback_msg : ""))

// ============================================================================
// Per-document DocState (lazy in headless JS mode)
// ============================================================================

static DocState* get_or_create_state() {
    DomDocument* doc = (DomDocument*)dom_get_document();
    if (!doc) return nullptr;
    if (doc->state) return doc->state;
    if (!doc->document_pool) return nullptr;
    return dom_engine_document_ensure_state(doc, "dom_selection");
}

// ============================================================================
// Range / Selection wrappers — native host VMaps carry the native pointer.
// Property reads/writes route through the Jube declared-interface records for
// the wrapper's host type. No JS-visible private properties or Map markers are
// needed on the wrapper.
// ============================================================================

extern "C" Item vmap_new(void);

extern "C" const void* radiant_dom_range_host_type(void);
extern "C" const void* radiant_dom_selection_host_type(void);

// Forward decls
static Item build_range_object(DomRange* r);
static Item build_selection_object(DomSelection* s);
static inline void range_sync_props(Item, DomRange*);
static inline void selection_sync_props(Item, DomSelection*);
extern "C" Item dom_range_to_string_value(Item obj);
extern "C" Item dom_selection_to_string_value(Item obj);

// Identity / unwrap ----------------------------------------------------------

extern "C" bool dom_item_is_range(Item item) {
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_VMAP) {
        return item.vmap &&
            item.vmap->host_type == radiant_dom_range_host_type() &&
            item.vmap->host_data != nullptr;
    }
    return false;
}

extern "C" bool dom_item_is_selection(Item item) {
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_VMAP) {
        return item.vmap &&
            item.vmap->host_type == radiant_dom_selection_host_type() &&
            item.vmap->host_data != nullptr;
    }
    return false;
}

static inline void* dom_host_data(Item obj, bool (*is_type)(Item)) {
    if (!is_type(obj)) return nullptr;
    if (get_type_id(obj) == LMD_TYPE_VMAP) return obj.vmap->host_data;
    return obj.map->data;
}
static inline DomRange* range_from(Item obj) {
    return (DomRange*)dom_host_data(obj, dom_item_is_range);
}
static inline DomSelection* selection_from(Item obj) {
    return (DomSelection*)dom_host_data(obj, dom_item_is_selection);
}

static bool selection_state_set(DomSelection* s,
                                const DomBoundary* anchor,
                                const DomBoundary* focus,
                                const char** out_exception) {
    if (!s || !s->state) {
        if (out_exception) *out_exception = "InvalidStateError";
        return false;
    }
    return state_store_set_selection(s->state, anchor, focus, out_exception);
}
JS_FORWARD_STATIC_RETURN(bool, selection_state_clear, (DomSelection* s,                                   const char** out_exception), selection_state_set, (s, nullptr, nullptr, out_exception))

// The realm lookup this used to open-code now lives behind dom.h's seam, so
// Range/Selection wrappers and the CSSOM/SVG builders share one answer.
JS_FORWARD_STATIC_ITEM(get_dom_constructor_prototype, (const char* ctor_name),
    dom_realm_constructor_prototype, (ctor_name))

#define JS_DOM_PROTOTYPE_VALUE(name, class_name) \
    extern "C" Item name(void) { return get_dom_constructor_prototype(class_name); }
JS_DOM_PROTOTYPE_VALUE(dom_range_get_prototype_value, "Range")
JS_DOM_PROTOTYPE_VALUE(dom_selection_get_prototype_value, "Selection")
#undef JS_DOM_PROTOTYPE_VALUE

// Reuse cached JS wrapper if the native object already has one; else build.
static Item js_object_for_range(DomRange* r) {
    if (!r) return ItemNull;
    if (r->host_wrapper_root) return (Item){ .item = r->host_wrapper_root };
    return build_range_object(r);
}
static Item js_object_for_selection(DomSelection* s) {
    if (!s) return ItemNull;
    if (s->host_wrapper_root) return (Item){ .item = s->host_wrapper_root };
    return build_selection_object(s);
}

// ============================================================================
// Argument helpers
// ============================================================================

static DomNode* node_arg(Item v) {
    TypeId type = get_type_id(v);
    if (type == LMD_TYPE_NULL || type == LMD_TYPE_UNDEFINED) return nullptr;
    void* p = dom_unwrap_element(v);
    if (!p) {
        Item doc_obj = js_get_document_object_value();
        if (v.item == doc_obj.item) {
            p = dom_unwrap_element(doc_obj);
        }
    }
    if (!p) {
        Item node_type = js_get_reference(v, make_key("nodeType"));
        if (item_to_int(node_type) == 9) {
            p = dom_unwrap_element(js_get_document_object_value());
        }
    }
    return (DomNode*)p;
}

static DomElement* active_text_control_for_selection(DomSelection* s) {
    if (!s || !s->state) return nullptr;
    DocState* state = s->state;
    if (state->sel.kind == EDIT_SEL_TEXT_CONTROL &&
        state->sel.control && tc_is_text_control(state->sel.control)) {
        return state->sel.control;
    }
    DomElement* control = tc_get_active_element(state);
    if (control && tc_is_text_control(control)) return control;
    control = tc_get_last_focused_text_control(state);
    if (control && tc_is_text_control(control)) return control;
    View* focused = focus_get(state);
    if (focused && focused->is_element()) {
        DomElement* elem = focused->as_element();
        if (elem && tc_is_text_control(elem)) return elem;
    }
    DomElement* current = (DomElement*)dom_current_active_text_control();
    if (current && tc_is_text_control(current)) {
        DocState* current_state = current->doc ? (DocState*)current->doc->state : nullptr;
        if (!current_state || current_state == state) return current;
    }
    return nullptr;
}

static DocState* state_for_text_control_selection(DomSelection* s,
                                                  DomElement* control) {
    DocState* state = control && control->doc ?
        (DocState*)control->doc->state : nullptr;
    return state ? state : (s ? s->state : nullptr);
}

// Resolve the DomDocument owning `n` by walking up to the nearest DomElement.


static bool node_is_document_fragment(DomNode* n) {
    if (!n || !n->is_element()) return false;
    DomElement* elem = n->as_element();
    return elem && elem->tag_name() &&
        strcmp(elem->tag_name(), "#document-fragment") == 0;
}

// Returns true iff `n` is reachable from the selection's associated document.
// Shadow roots are parentless document fragments in our native DOM, so walk
// through their native host pointer before applying the document-root test.
// Plain detached DocumentFragments still abort, matching Selection's "same
// tree" behavior.
//
// Important: the selection's document may NOT be the thread-local active
// document — e.g. when JS holds a reference to an iframe's
// contentWindow.getSelection() and calls addRange after the active doc has
// been restored to the parent doc. We resolve the selection's doc via its
// `state` field (each DomDocument owns one DocState).
static bool node_in_selection_doc(DomNode* n, DomSelection* s) {
    // A NULL node means the boundary hasn't been positioned yet (freshly-created
    // Range defaults to (NULL, 0)). Treat as in-document so that addRange of a
    // brand-new Range still adds it (per spec, the Range belongs to the doc).
    if (!n) return true;
    DomDocument* sel_doc = nullptr;
    if (s && s->state) {
        // Walk node up to find its doc, then prefer that as the selection's
        // doc when the doc's state matches the selection's state.
        DomDocument* nd = dom_node_ancestor_document(n);
        if (nd && nd->state == s->state) sel_doc = nd;
    }
    if (!sel_doc) sel_doc = (DomDocument*)dom_get_document();
    if (!sel_doc) return false;
    DomNode* doc_stub = (DomNode*)sel_doc->js.doc_node;
    DomNode* root = (DomNode*)sel_doc->root;
    DomNode* cur = n;
    while (cur) {
        if (node_is_document_fragment(cur)) {
            DomElement* frag = cur->as_element();
            if (frag && frag->shadow_host_element() && frag->doc == sel_doc) {
                cur = (DomNode*)frag->shadow_host_element();
                continue;
            }
            return false;
        }
        if (cur == doc_stub) return true;
        if (root && cur == root) return true;
        cur = cur->parent;
    }
    return false;
}

// Backwards-compatible wrapper: when no selection is available at the call
// site, fall back to the thread-local active document.
JS_FORWARD_STATIC_RETURN(bool, node_in_active_document, (DomNode* n, DomSelection* s), node_in_selection_doc, (n, s))

// ============================================================================
// Range methods
// ============================================================================

typedef bool (*DomRangeOffsetSetter)(DomRange*, DomNode*, uint32_t, const char**);

static Item js_range_set_offset(Item self_v, Item node_arg_v, Item offset_arg_v,
        DomRangeOffsetSetter setter, const char* message) {
    DomRange* r = range_from(self_v);
    if (!r) return make_undef();
    DomNode* n = node_arg(node_arg_v);
    if (!n) return throw_dom_exception("TypeError", "node is not a Node");
    const char* exc = nullptr;
    if (!setter(r, n, (uint32_t)item_to_int(offset_arg_v), &exc)) {
        return throw_from_dom_exc(exc, message);
    }
    range_sync_props(self_v, r);
    return make_undef();
}
JS_FORWARD_ITEM(js_range_set_start, (Item self_v, Item node_arg_v, Item offset_arg_v), js_range_set_offset, (self_v, node_arg_v, offset_arg_v, dom_range_set_start, "Range.setStart failed"))
JS_FORWARD_ITEM(js_range_set_end, (Item self_v, Item node_arg_v, Item offset_arg_v), js_range_set_offset, (self_v, node_arg_v, offset_arg_v, dom_range_set_end, "Range.setEnd failed"))

#define JS_RANGE_NODE_MUTATOR(name, operation, message) \
    extern "C" Item name(Item self_v, Item node_v) { \
        DomRange* r = range_from(self_v); if (!r) return make_undef(); \
        DomNode* n = node_arg(node_v); \
        if (!n) return throw_dom_exception("TypeError", "node is not a Node"); \
        const char* exc = nullptr; \
        if (!operation(r, n, &exc)) return throw_from_dom_exc(exc, message); \
        range_sync_props(self_v, r); \
        return make_undef(); \
    }
JS_RANGE_NODE_MUTATOR(js_range_set_start_before, dom_range_set_start_before,
    "Range.setStartBefore failed")
JS_RANGE_NODE_MUTATOR(js_range_set_start_after, dom_range_set_start_after,
    "Range.setStartAfter failed")
JS_RANGE_NODE_MUTATOR(js_range_set_end_before, dom_range_set_end_before,
    "Range.setEndBefore failed")
JS_RANGE_NODE_MUTATOR(js_range_set_end_after, dom_range_set_end_after,
    "Range.setEndAfter failed")
#undef JS_RANGE_NODE_MUTATOR

extern "C" Item js_range_collapse(Item self_v, Item to_start_v) {
    DomRange* r = range_from(self_v); if (!r) return make_undef();
    bool to_start = false;
    TypeId t = get_type_id(to_start_v);
    if (t != LMD_TYPE_NULL && t != LMD_TYPE_UNDEFINED) {
        to_start = item_to_bool(to_start_v);
    }
    dom_range_collapse(r, to_start);
    range_sync_props(self_v, r);
    return make_undef();
}

typedef bool (*DomRangeNodeOperation)(DomRange*, DomNode*, const char**);

static Item js_range_node_operation(Item self_v, Item node_v,
                                    DomRangeNodeOperation operation,
                                    const char* message) {
    DomRange* r = range_from(self_v); if (!r) return make_undef();
    DomNode* n = node_arg(node_v);
    if (!n) return throw_dom_exception("TypeError", "node is not a Node");
    const char* exc = nullptr;
    if (!operation(r, n, &exc)) {
        return throw_from_dom_exc(exc, message);
    }
    range_sync_props(self_v, r);
    return make_undef();
}
JS_FORWARD_ITEM(js_range_select_node, (Item self_v, Item node_v), js_range_node_operation, (self_v, node_v, dom_range_select_node, "Range.selectNode failed"))
JS_FORWARD_ITEM(js_range_select_node_contents, (Item self_v, Item node_v), js_range_node_operation, (self_v, node_v, dom_range_select_node_contents, "Range.selectNodeContents failed"))

extern "C" Item js_range_clone_range(Item self_v) {
    DomRange* r = range_from(self_v); if (!r) return ItemNull;
    DomRange* clone = dom_range_clone(r);
    if (!clone) return ItemNull;
    return build_range_object(clone);
}

extern "C" Item js_range_compare_boundary_points(Item self_v, Item how_v, Item other_v) {
    DomRange* r = range_from(self_v); if (!r) return make_int(0);
    int how = item_to_int(how_v);
    DomRange* other = range_from(other_v);
    if (!other) return throw_dom_exception("TypeError", "argument is not a Range");
    const char* exc = nullptr;
    int result = dom_range_compare_boundary_points(
        r, (DomRangeCompareHow)how, other, &exc);
    if (exc) return throw_from_dom_exc(exc, "compareBoundaryPoints failed");
    return make_int(result);
}

extern "C" Item js_range_compare_point(Item self_v, Item node_v, Item offset_v) {
    DomRange* r = range_from(self_v); if (!r) return make_int(0);
    DomNode* n = node_arg(node_v);
    if (!n) return throw_dom_exception("TypeError", "node is not a Node");
    const char* exc = nullptr;
    int result = dom_range_compare_point(r, n, (uint32_t)item_to_int(offset_v), &exc);
    if (exc) return throw_from_dom_exc(exc, "comparePoint failed");
    return make_int(result);
}

extern "C" Item js_range_is_point_in_range(Item self_v, Item node_v, Item offset_v) {
    DomRange* r = range_from(self_v); if (!r) return make_bool(false);
    DomNode* n = node_arg(node_v);
    if (!n) return make_bool(false);
    return make_bool(dom_range_is_point_in_range(r, n, (uint32_t)item_to_int(offset_v)));
}

extern "C" Item js_range_intersects_node(Item self_v, Item node_v) {
    DomRange* r = range_from(self_v); if (!r) return make_bool(false);
    DomNode* n = node_arg(node_v);
    if (!n) return make_bool(false);
    return make_bool(dom_range_intersects_node(r, n));
}

// per spec, detach() is a no-op (legacy)
JS_FORWARD_ITEM(js_range_detach, (Item self_v), make_undef, ())

#define JS_DOM_SELF_ALIAS(name, target) \
    extern "C" Item name(Item self_v) { return target(self_v); }
JS_DOM_SELF_ALIAS(js_range_to_string, dom_range_to_string_value)

struct RangeClientRectCollector {
    Item array;
    LambdaMutableHandle<Item>* array_handle;
    DomDocument* doc;
    bool plain;
    bool project;
    RdtMatrix matrix;
    RdtLogicalPoint origin;
    uint32_t count;
    float left;
    float top;
    float right;
    float bottom;
};

static void js_range_collect_rect(float x, float y, float w, float h,
                                  void* userdata) {
    RangeClientRectCollector* collector =
        (RangeClientRectCollector*)userdata;
    if (!collector) return;
    Item array = collector->array_handle
        ? collector->array_handle->get() : collector->array;
    if (collector->project) {
        // range fragments are in the untransformed CSS plane; map them through the host's painted plane.
        float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
        if (!rdt_matrix_project_rect_bounds(&collector->matrix,
                x - collector->origin.x, y - collector->origin.y,
                x + w - collector->origin.x, y + h - collector->origin.y,
                &left, &top, &right, &bottom)) return;
        x = left; y = top; w = right - left; h = bottom - top;
    }
    js_array_push(array, collector->plain
        ? dom_make_rect_data(collector->doc, x, y, w, h) : dom_make_rect(x, y, w, h));
    if (collector->count == 0) {
        collector->left = x;
        collector->top = y;
        collector->right = x + w;
        collector->bottom = y + h;
    } else {
        if (x < collector->left) collector->left = x;
        if (y < collector->top) collector->top = y;
        if (x + w > collector->right) collector->right = x + w;
        if (y + h > collector->bottom) collector->bottom = y + h;
    }
    collector->count++;
}

static RangeClientRectCollector js_range_collect_client_rects(
        DomRange* r, bool plain = false, DomElement* host = nullptr) {
    RangeClientRectCollector collector;
    memset(&collector, 0, sizeof(collector));
    RootFrame roots(1);
    Rooted<Item> array_root(roots, js_array_new(0));
    LambdaMutableHandle<Item> array_handle(array_root);
    collector.array_handle = &array_handle;
    if (!r) {
        collector.array = array_root.get();
        collector.array_handle = nullptr;
        return collector;
    }
    DomDocument* doc = dom_node_ancestor_document(r->start.node);
    if (!doc) doc = dom_node_ancestor_document(r->end.node);
    bool geometry_ready = !doc || dom_ensure_geometry_snapshot(doc);
    collector.doc = doc;
    collector.plain = plain;
    if (host && geometry_ready) {
        if (!dom_engine_element_client_frame(host, &collector.matrix, &collector.origin.x, &collector.origin.y)) {
            collector.array = array_root.get();
            collector.array_handle = nullptr;
            return collector;
        }
        collector.project = true;
    }
    if (geometry_ready) {
        DomNode* selected = nullptr;
        if (r->start.node == r->end.node &&
            r->end.offset == r->start.offset + 1 && r->start.node &&
            r->start.node->is_element()) {
            selected = dom_range_child_at_boundary_offset(
                r->start.node->as_element(), r->start.offset);
        }
        // A selected element contributes its border box even when layout
        // skips its descendants under content-visibility.
        if (selected && selected->is_element() &&
            selected->view_type != RDT_VIEW_NONE &&
            selected->as_element()->display.outer != CSS_VALUE_CONTENTS) {
            float x = 0.0f;
            float y = 0.0f;
            float w = 0.0f;
            float h = 0.0f;
            dom_engine_visual_bounds(static_cast<View*>(selected), &x, &y, &w, &h);
            js_range_collect_rect(x, y, w, h, &collector);
        }
        // Editor decorations need the same glyph resolver as the caret; the
        // null-context fallback distributes offsets evenly across proportional text.
        UiContext* ui = doc ? static_cast<UiContext*>(doc->js.host_ui_context) : nullptr;
        if (host) dom_range_for_each_rect(r, ui, js_range_collect_rect, &collector);
        else dom_range_for_each_client_rect(r, ui, js_range_collect_rect, &collector);
    }
    collector.array = array_root.get();
    collector.array_handle = nullptr;
    return collector;
}

extern "C" Item js_range_get_client_rects(Item self_v) {
    RangeClientRectCollector collector =
        js_range_collect_client_rects(range_from(self_v));
    return dom_static_rect_list_from_array(collector.array);
}

extern "C" Item js_range_get_bounding_client_rect(Item self_v) {
    RangeClientRectCollector collector =
        js_range_collect_client_rects(range_from(self_v));
    if (collector.count == 0) return dom_make_rect(0, 0, 0, 0);
    return dom_make_rect(collector.left, collector.top,
        collector.right - collector.left, collector.bottom - collector.top);
}

extern "C" Item dom_range_to_string_value(Item obj) {
    DomRange* r = range_from(obj);
    if (!r) return make_str("");
    char* s = dom_range_to_string(r);
    if (!s) return make_str("");
    Item it = make_str(s);
    mem_free(s);
    return it;
}

// Phase 4 — mutation methods
extern "C" Item js_range_delete_contents(Item self_v) {
    DomRange* r = range_from(self_v); if (!r) return make_undef();
    const char* exc = nullptr;
    if (!dom_range_delete_contents(r, &exc)) {
        return throw_from_dom_exc(exc, "deleteContents failed");
    }
    return make_undef();
}

typedef DomElement* (*DomRangeFragmentOperation)(DomRange*, const char**);

static Item js_range_fragment_operation(Item self_v,
                                        DomRangeFragmentOperation operation,
                                        const char* message, bool undefined_on_invalid) {
    DomRange* r = range_from(self_v); if (!r) return ItemNull;
    const char* exc = nullptr;
    DomElement* frag = operation(r, &exc);
    if (exc && !frag) return throw_from_dom_exc(exc, message);
    if (undefined_on_invalid && !frag) return make_undef();
    return frag ? dom_wrap_element(frag) : ItemNull;
}
JS_FORWARD_ITEM(js_range_extract_contents, (Item self_v), js_range_fragment_operation, (self_v, dom_range_extract_contents, "extractContents failed", false))
JS_FORWARD_ITEM(js_range_clone_contents, (Item self_v), js_range_fragment_operation, (self_v, dom_range_clone_contents, "cloneContents failed", false))

extern "C" Item dom_range_create_contextual_fragment(Item self_v, Item markup) {
    RootFrame roots(3);
    Rooted<Item> owner(roots, self_v), source(roots, markup), start(roots, ItemNull);
    if (!range_from(owner.get())) return throw_dom_exception("TypeError", "Range receiver required");
    source.set(js_to_string(source.get()));
    JS_RETURN_IF_ERROR(source.get());
    // DOMString conversion may move the live range; choose its context afterwards.
    start.set(js_range_get_start_container(owner.get()));
    return dom_parse_contextual_fragment(start.get(), source.get());
}

JS_FORWARD_ITEM(js_range_insert_node, (Item self_v, Item node_v), js_range_node_operation, (self_v, node_v, dom_range_insert_node, "insertNode failed"))
JS_FORWARD_ITEM(js_range_surround_contents, (Item self_v, Item node_v), js_range_node_operation, (self_v, node_v, dom_range_surround_contents, "surroundContents failed"))

// ============================================================================
// Range constructor / property dispatch
// ============================================================================

// No-op now — properties are read on demand via dom_range_get_property.
// The call sites in mutation methods are kept as documentation cues.
static inline void range_sync_props(Item /*obj*/, DomRange* /*r*/) {}

static Item build_range_object(DomRange* r) {
    if (!r) return ItemNull;
    Item obj = vmap_new();
    if (get_type_id(obj) != LMD_TYPE_VMAP || !obj.vmap) return ItemNull;
    // Range wrappers have no Map shell; the host brand is the unwrap invariant.
    obj.vmap->host_type = radiant_dom_range_host_type();
    obj.vmap->host_data = r;
    r->host_wrapper_root = obj.item;
    if (!heap_try_register_gc_root(&r->host_wrapper_root)) {
        r->host_wrapper_root = 0;
        return obj;
    }
    r->host_wrapper = obj.vmap;
    dom_range_retain(r);  // released in dom_selection_reset
    return obj;
}

// Receiver-explicit per-property getters — consumed by the radiant module's
// declared-interface bindings through the Jube host API (DOM3); the strcmp
// dispatch chains they replace are gone.
static Item js_range_wrap_boundary_node(DomNode* node) {
    if (!node) return ItemNull;
    if (node->is_element()) {
        DomElement* element = node->as_element();
        if (element->doc && element->doc->js.doc_node == element) {
            // The synthetic document node uses element storage; <html> is a real element.
            return dom_owner_document_for_node(node);
        }
    }
    return dom_wrap_element(node);
}

#define JS_RANGE_GETTER(name, expression) \
    extern "C" Item name(Item self_v) { \
        DomRange* r = range_from(self_v); \
        return r ? (expression) : ItemNull; \
    }
JS_RANGE_GETTER(js_range_get_start_container,
    js_range_wrap_boundary_node(r->start.node))
JS_RANGE_GETTER(js_range_get_start_offset, make_int((int64_t)r->start.offset))
JS_RANGE_GETTER(js_range_get_end_container,
    js_range_wrap_boundary_node(r->end.node))
JS_RANGE_GETTER(js_range_get_end_offset, make_int((int64_t)r->end.offset))
JS_RANGE_GETTER(js_range_get_collapsed, make_bool(dom_range_collapsed(r)))
JS_RANGE_GETTER(js_range_get_common_ancestor,
    js_range_wrap_boundary_node(dom_range_common_ancestor(r)))
#undef JS_RANGE_GETTER

// ============================================================================
// Selection methods
// ============================================================================

extern "C" Item js_selection_get_range_at(Item self_v, Item index_v) {
    DomSelection* s = selection_from(self_v);
    if (!s) return ItemNull;
    const char* exc = nullptr;
    DomRange* r = dom_selection_get_range_at(s, (uint32_t)item_to_int(index_v), &exc);
    if (!r) {
        return throw_from_dom_exc(exc ? exc : "IndexSizeError",
                                  "Selection.getRangeAt: bad index");
    }
    return js_object_for_range(r);
}

extern "C" Item js_selection_add_range(Item self_v, Item range_v) {
    DomSelection* s = selection_from(self_v); if (!s) return make_undef();
    DomRange* r = range_from(range_v);
    if (!r) return throw_dom_exception("TypeError", "argument is not a Range");
    // Script Selection exposes one Range; extra native ranges belong to table-cell editing.
    if (dom_selection_range_count(s) != 0) return make_undef();
    // Per spec: if range's root is not the document associated with this,
    // return (do nothing). The WPT tests assert rangeCount is unchanged.
    if (!node_in_active_document(r->start.node, s) ||
        !node_in_active_document(r->end.node, s)) {
        return make_undef();
    }
    const char* exc = nullptr;
    if (!state_store_add_selection_range(s->state, r, &exc)) {
        return throw_from_dom_exc(exc, "Selection.addRange failed");
    }
    selection_sync_props(self_v, s);
    return make_undef();
}

extern "C" Item js_selection_remove_range(Item self_v, Item range_v) {
    DomSelection* s = selection_from(self_v); if (!s) return make_undef();
    DomRange* r = range_from(range_v);
    if (!r) return throw_dom_exception("NotFoundError", "range not in selection");
    // Per WHATWG: throw NotFoundError if the range isn't in the selection.
    bool in_sel = false;
    uint32_t rc = dom_selection_range_count(s);
    for (uint32_t i = 0; i < rc; i++) {
        const char* exc = nullptr;
        if (dom_selection_get_range_at(s, i, &exc) == r) { in_sel = true; break; }
    }
    if (!in_sel) return throw_dom_exception("NotFoundError", "range not in selection");
    const char* exc = nullptr;
    if (!state_store_remove_selection_range(s->state, r, &exc)) {
        return throw_from_dom_exc(exc, "Selection.removeRange failed");
    }
    selection_sync_props(self_v, s);
    return make_undef();
}

#define JS_SELECTION_CLEAR(name, message) \
extern "C" Item name(Item self_v) { \
    DomSelection* s = selection_from(self_v); if (!s) return make_undef(); \
    const char* exc = nullptr; \
    if (!selection_state_clear(s, &exc)) { \
        return throw_from_dom_exc(exc, message); \
    } \
    selection_sync_props(self_v, s); \
    return make_undef(); \
}
JS_SELECTION_CLEAR(js_selection_remove_all_ranges, "removeAllRanges failed")
JS_SELECTION_CLEAR(js_selection_empty, "empty failed")
#undef JS_SELECTION_CLEAR

extern "C" Item js_selection_collapse(Item self_v, Item node_v, Item offset_v) {
    DomSelection* s = selection_from(self_v); if (!s) return make_undef();
    DomNode* n = node_arg(node_v);
    // per spec: collapse(null) clears the selection
    if (!n && get_type_id(node_v) == LMD_TYPE_NULL) {
        const char* exc = nullptr;
        if (!selection_state_clear(s, &exc)) {
            return throw_from_dom_exc(exc, "Selection.collapse(null) failed");
        }
        selection_sync_props(self_v, s);
        return make_undef();
    }
    if (!n) return throw_dom_exception("TypeError", "node is not a Node");
    // Per spec: throw InvalidNodeTypeError if node is a DocumentType.
    if (n->node_type == DOM_NODE_DOCTYPE) {
        return throw_dom_exception("InvalidNodeTypeError",
                                   "Selection.collapse: node must not be a DocumentType");
    }
    // Per spec: offset bounds check happens BEFORE the document-root check.
    uint32_t off = (uint32_t)item_to_int(offset_v);
    if (off > dom_node_boundary_length(n)) {
        return throw_dom_exception("IndexSizeError",
                                   "Selection.collapse: offset is out of bounds");
    }
    // Per spec: if node's root is not the document associated with this,
    // abort (no-op — the selection is unchanged, no range is added).
    if (!node_in_active_document(n, s)) {
        return make_undef();
    }
    const char* exc = nullptr;
    DomBoundary caret = { n, off };
    if (!selection_state_set(s, &caret, &caret, &exc)) {
        return throw_from_dom_exc(exc, "Selection.collapse failed");
    }
    extern void dom_focus_if_editing_host_for_selection(void* dom_node);
    dom_focus_if_editing_host_for_selection((void*)n);
    selection_sync_props(self_v, s);
    return make_undef();
}

#define JS_DOM_SELECTION_ALIAS(name, target) \
    extern "C" Item name(Item self_v, Item node_v, Item offset_v) { \
        return target(self_v, node_v, offset_v); \
    }
JS_DOM_SELECTION_ALIAS(js_selection_set_position, js_selection_collapse)
#undef JS_DOM_SELECTION_ALIAS

static Item js_selection_collapse_to_edge(Item self_v, bool to_end) {
    DomSelection* s = selection_from(self_v); if (!s) return make_undef();
    DomElement* control = active_text_control_for_selection(s);
    if (control) {
        tc_ensure_init(control);
        FormControlProp* form = control->form_storage();
        uint32_t edge = form ? (to_end ? form->selection_end : form->selection_start) : 0;
        DocState* state = state_for_text_control_selection(s, control);
        state_store_set_text_control_selection(state, control,
            edge, edge, 0);
        selection_sync_props(self_v, s);
        return make_undef();
    }
    if (s->range_count == 0 || !s->ranges[0]) {
        return throw_from_dom_exc("InvalidStateError",
            to_end ? "collapseToEnd failed" : "collapseToStart failed");
    }
    DomBoundary edge = to_end ? s->ranges[0]->end : s->ranges[0]->start;
    const char* exc = nullptr;
    if (!selection_state_set(s, &edge, &edge, &exc)) {
        return throw_from_dom_exc(exc,
            to_end ? "collapseToEnd failed" : "collapseToStart failed");
    }
    selection_sync_props(self_v, s);
    return make_undef();
}

#define JS_DOM_SELECTION_EDGE_ALIAS(name, to_end) \
    extern "C" Item name(Item self_v) { \
        return js_selection_collapse_to_edge(self_v, to_end); \
    }
JS_DOM_SELECTION_EDGE_ALIAS(js_selection_collapse_to_start, false)
JS_DOM_SELECTION_EDGE_ALIAS(js_selection_collapse_to_end, true)
#undef JS_DOM_SELECTION_EDGE_ALIAS

extern "C" Item js_selection_extend(Item self_v, Item node_v, Item offset_v) {
    DomSelection* s = selection_from(self_v); if (!s) return make_undef();
    DomNode* n = node_arg(node_v);
    TypeId node_type = get_type_id(node_v);
    if (!n) {
        if (node_type == LMD_TYPE_UNDEFINED) {
            return throw_dom_exception("TypeError",
                                       "Failed to execute 'extend' on 'Selection': 1 argument required, but only 0 present.");
        } else {
            return throw_dom_exception("TypeError",
                                       "Failed to execute 'extend' on 'Selection': parameter 1 is not of type 'Node'.");
        }
        return make_undef();
    }
    // A foreign or detached root is a no-op. Its offset is irrelevant because
    // this Selection cannot form a boundary there.
    if (!node_in_active_document(n, s)) {
        return make_undef();
    }
    if (n->node_type == DOM_NODE_DOCTYPE) {
        return throw_dom_exception("InvalidNodeTypeError",
                                   "Selection.extend: node must not be a DocumentType");
    }
    uint32_t off = (uint32_t)item_to_int(offset_v);
    uint32_t node_len = dom_node_boundary_length(n);
    if (off > node_len) {
        char msg[160];
        snprintf(msg, sizeof(msg),
                 "Failed to execute 'extend' on 'Selection': The offset %u is larger than the node's length (%u).",
                 off, node_len);
        return throw_dom_exception("IndexSizeError", msg);
    }
    if (s->range_count == 0 || !s->ranges[0]) {
        return throw_from_dom_exc("InvalidStateError", "Selection.extend failed");
    }
    const char* exc = nullptr;
    DomBoundary anchor = dom_selection_anchor_boundary(s);
    DomBoundary focus = { n, off };
    DomBoundaryOrder order = dom_boundary_compare(&anchor, &focus);
    bool ok = false;
    if (order == DOM_BOUNDARY_DISJOINT) {
        ok = selection_state_set(s, &focus, &focus, &exc);
    } else {
        ok = selection_state_set(s, &anchor, &focus, &exc);
    }
    if (!ok) {
        return throw_from_dom_exc(exc, "Selection.extend failed");
    }
    selection_sync_props(self_v, s);
    return make_undef();
}

extern "C" Item js_selection_set_base_and_extent(Item self_v, Item anchor_node_v, Item anchor_off_v,
                                                  Item focus_node_v,  Item focus_off_v) {
    DomSelection* s = selection_from(self_v); if (!s) return make_undef();
    // Per WebIDL, all four arguments are required: missing args (passed as
    // undefined) → TypeError.
    TypeId ta = get_type_id(anchor_off_v);
    TypeId tf = get_type_id(focus_off_v);
    if (ta == LMD_TYPE_UNDEFINED || tf == LMD_TYPE_UNDEFINED ||
        get_type_id(focus_node_v) == LMD_TYPE_UNDEFINED) {
        return throw_dom_exception("TypeError", "setBaseAndExtent: 4 arguments required");
    }
    DomNode* an = node_arg(anchor_node_v);
    DomNode* fn = node_arg(focus_node_v);
    if ((an && an->node_type == DOM_NODE_DOCTYPE) ||
        (fn && fn->node_type == DOM_NODE_DOCTYPE)) {
        return throw_dom_exception("InvalidNodeTypeError",
                                   "setBaseAndExtent: node must not be a DocumentType");
    }
    if (!an || !fn) return throw_dom_exception("TypeError", "node is not a Node");
    // Web IDL converts offsets to unsigned long; negative values wrap and
    // must fail the boundary-length check instead of clamping to zero.
    if (item_to_int(anchor_off_v) < 0 ||
        item_to_int(focus_off_v) < 0) {
        return throw_dom_exception("IndexSizeError",
                                   "setBaseAndExtent: offset is out of bounds");
    }
    // Per spec: if either node isn't a descendant of the document, abort
    // (selection is left empty — do not add a range).
    if (!node_in_active_document(an, s) || !node_in_active_document(fn, s)) {
        const char* exc = nullptr;
        if (!selection_state_clear(s, &exc)) {
            return throw_from_dom_exc(exc, "setBaseAndExtent clear failed");
        }
        selection_sync_props(self_v, s);
        return make_undef();
    }
    const char* exc = nullptr;
    DomBoundary anchor = {
        an,
        selection_text_offset_from_item(an, anchor_off_v)
    };
    DomBoundary focus = {
        fn,
        selection_text_offset_from_item(fn, focus_off_v)
    };
    if (!selection_state_set(s, &anchor, &focus, &exc)) {
        return throw_from_dom_exc(exc, "setBaseAndExtent failed");
    }
    extern void dom_focus_if_editing_host_for_selection(void* dom_node);
    dom_focus_if_editing_host_for_selection((void*)fn);
    selection_sync_props(self_v, s);
    return make_undef();
}

extern "C" Item js_selection_select_all_children(Item self_v, Item node_v) {
    DomSelection* s = selection_from(self_v); if (!s) return make_undef();
    DomNode* n = node_arg(node_v);
    if (!n) return throw_dom_exception("TypeError", "node is not a Node");
    // Per spec: throw InvalidNodeTypeError if node is a DocumentType.
    if (n->node_type == DOM_NODE_DOCTYPE) {
        return throw_dom_exception("InvalidNodeTypeError",
                                   "Selection.selectAllChildren: node must not be a DocumentType");
    }
    // Per spec: if node's root is not the document associated with this,
    // abort (no-op).
    if (!node_in_active_document(n, s)) {
        return make_undef();
    }
    uint32_t child_count = 0;
    if (n->is_element()) {
        for (DomNode* c = n->as_element()->first_child; c; c = c->next_sibling) {
            child_count++;
        }
    }
    const char* exc = nullptr;
    DomBoundary start = { n, 0 };
    DomBoundary end = { n, child_count };
    if (!selection_state_set(s, &start, &end, &exc)) {
        return throw_from_dom_exc(exc, "selectAllChildren failed");
    }
    selection_sync_props(self_v, s);
    return make_undef();
}

extern "C" Item js_selection_contains_node(Item self_v, Item node_v, Item allow_partial_v) {
    DomSelection* s = selection_from(self_v); if (!s) return make_bool(false);
    DomNode* n = node_arg(node_v);
    if (!n) {
        return throw_dom_exception("TypeError",
                                   "Failed to execute 'containsNode' on 'Selection': parameter 1 is not of type 'Node'.");
    }
    bool partial = false;
    TypeId t = get_type_id(allow_partial_v);
    if (t != LMD_TYPE_NULL && t != LMD_TYPE_UNDEFINED) partial = item_to_bool(allow_partial_v);
    return make_bool(dom_selection_contains_node(s, n, partial));
}

extern "C" Item js_selection_delete_from_document(Item self_v) {
    DomSelection* s = selection_from(self_v); if (!s) return make_undef();
    const char* exc = nullptr;
    if (!state_store_delete_selection_from_document(s->state, &exc)) {
        return throw_from_dom_exc(exc, "deleteFromDocument failed");
    }
    selection_sync_props(self_v, s);
    return make_undef();
}

#define JS_DOM_SELF_ALIAS(name, target) \
    extern "C" Item name(Item self_v) { return target(self_v); }
JS_DOM_SELF_ALIAS(js_selection_to_string, dom_selection_to_string_value)
#undef JS_DOM_SELF_ALIAS

extern "C" Item dom_selection_to_string_value(Item obj) {
    DomSelection* s = selection_from(obj);
    // Per WPT stringifier_editable_element.tentative.html: when a focused
    // text control has a non-empty selection, getSelection().toString()
    // returns the visible selected substring of the control — even when
    // the document selection itself is empty.
    extern String* dom_active_text_control_selected_text(void);
    String* tc_str = dom_active_text_control_selected_text();
    if (tc_str) {
        return (Item){.item = s2it(tc_str)};
    }
    if (!s) return make_str("");
    if (dom_selection_range_count(s) == 0) return make_str("");
    DomRange* r = dom_selection_get_range_at(s, 0, nullptr);
    if (!r) return make_str("");
    char* out = dom_range_to_string_ex(r, DOM_STRINGIFY_RENDERED);
    if (!out) return make_str("");
    Item it = make_str(out);
    mem_free(out);
    return it;
}

extern "C" Item js_selection_modify(Item self_v, Item alter_v, Item dir_v, Item gran_v) {
    DomSelection* s = selection_from(self_v); if (!s) return make_undef();
    const char* alter = fn_to_cstr(alter_v);
    const char* dir   = fn_to_cstr(dir_v);
    const char* gran  = fn_to_cstr(gran_v);
    const char* exc = nullptr;
    if (!state_store_modify_selection(s->state, alter, dir, gran, &exc)) {
        return throw_from_dom_exc(exc, "Selection.modify failed");
    }
    selection_sync_props(self_v, s);
    return make_undef();
}

// Internal-only: force the selection's direction field to a specific value.
// Used by the WPT testdriver Actions shim to model click-induced selections
// which (per Selection API issue 177) are 'none' even when non-collapsed.
// Not exposed to spec'd selection.* surface.
extern "C" Item js_selection_force_direction(Item self_v, Item dir_v) {
    DomSelection* s = selection_from(self_v); if (!s) return make_undef();
    const char* d = fn_to_cstr(dir_v);
    if (!d) return make_undef();
    if (strcmp(d, "none") == 0)          s->direction = DOM_SEL_DIR_NONE;
    else if (strcmp(d, "forward") == 0)  s->direction = DOM_SEL_DIR_FORWARD;
    else if (strcmp(d, "backward") == 0) s->direction = DOM_SEL_DIR_BACKWARD;
    return make_undef();
}

// ============================================================================
// Selection construction / property sync
// ============================================================================

static inline void selection_sync_props(Item /*obj*/, DomSelection* /*s*/) {}

static Item build_selection_object(DomSelection* s) {
    if (!s) return ItemNull;
    Item obj = vmap_new();
    if (get_type_id(obj) != LMD_TYPE_VMAP || !obj.vmap) return ItemNull;
    // Selection wrappers have no Map shell; the host brand is the unwrap invariant.
    obj.vmap->host_type = radiant_dom_selection_host_type();
    obj.vmap->host_data = s;
    s->host_wrapper_root = obj.item;
    if (!heap_try_register_gc_root(&s->host_wrapper_root)) {
        s->host_wrapper_root = 0;
        return obj;
    }
    s->host_wrapper = obj.vmap;
    return obj;
}

// Receiver-explicit per-property getters (DOM3 declared-interface bindings).
#define JS_SELECTION_GETTER(name, expression) \
    extern "C" Item name(Item self_v) { \
        DomSelection* s = selection_from(self_v); \
        return s ? (expression) : ItemNull; \
    }
static Item js_selection_node_value(DomNode* node) {
    return node ? dom_wrap_element(node) : ItemNull;
}
JS_SELECTION_GETTER(js_selection_get_anchor_node,
    js_selection_node_value(dom_selection_anchor_node(s)))
JS_SELECTION_GETTER(js_selection_get_anchor_offset,
    make_int((int64_t)dom_selection_anchor_offset(s)))
JS_SELECTION_GETTER(js_selection_get_focus_node,
    js_selection_node_value(dom_selection_focus_node(s)))
JS_SELECTION_GETTER(js_selection_get_focus_offset,
    make_int((int64_t)dom_selection_focus_offset(s)))
JS_SELECTION_GETTER(js_selection_get_is_collapsed,
    make_bool(dom_selection_is_collapsed(s)))
JS_SELECTION_GETTER(js_selection_get_range_count,
    make_int((int64_t)dom_selection_range_count(s)))
JS_SELECTION_GETTER(js_selection_get_type, make_str(dom_selection_type(s)))

extern "C" Item js_selection_get_direction(Item self_v) {
    DomSelection* s = selection_from(self_v);
    if (!s) return ItemNull;
    // collapsing the selected range preserves its direction (Selection API §2).
    if (s->range_count == 0) return make_str("none");
    switch (s->direction) {
        case DOM_SEL_DIR_FORWARD:  return make_str("forward");
        case DOM_SEL_DIR_BACKWARD: return make_str("backward");
        default:                   return make_str("none");
    }
}
#undef JS_SELECTION_GETTER

// ============================================================================
// Public entry points
// ============================================================================


// ESO113: explicit-document twins of the ambient entries. `dom.load` hands a
// script its document, and nothing makes that document "current" without a JS
// realm (dom_get_document is gated on js_active_runtime_state, and the storage
// is the realm's own state struct). A Lambda script names the document it means.
static DocState* state_for_document_item(Item doc_item, const char* owner) {
    DomDocument* doc = (DomDocument*)dom_document_from_item(doc_item);
    if (!doc) return nullptr;
    if (doc->state) return doc->state;
    if (!doc->document_pool) return nullptr;
    return dom_engine_document_ensure_state(doc, owner);
}

extern "C" Item dom_create_range_for(Item doc_item) {
    DocState* state = state_for_document_item(doc_item, "dom_selection");
    if (!state) return ItemNull;
    DomRange* r = dom_range_create(state);
    if (!r) return ItemNull;
    dom_range_link_into_state(state, r);
    return build_range_object(r);
}

static Item dom_transient_range_rects(Item host_item, DomBoundary first, DomBoundary last) {
    DomNode* host = node_arg(host_item);
    if (!host || !host->is_element() || !first.node || !last.node) return ItemNull;
    DocState* state = state_for_document_item(dom_core_owner_document(host_item), "dom_selection");
    if (!state) return ItemNull;
    DomRange* range = dom_range_create(state);
    if (!range) return ItemNull;
    const char* exception = nullptr;
    if (!dom_range_set_start(range, first.node, first.offset, &exception) ||
        !dom_range_set_end(range, last.node, last.offset, &exception)) {
        dom_range_release(range);
        return ItemNull;
    }
    // Geometry only needs the current layout; do not retain a live Range per spelling check.
    RootFrame roots(1);
    RangeClientRectCollector collector =
        js_range_collect_client_rects(range, true, host->as_element());
    Rooted<Item> rects(roots, collector.array);
    dom_range_release(range);
    return rects.get();
}

extern "C" Item dom_core_source_range_rects(Item host_item, Item start_item, Item end_item) {
    DomNode* host = node_arg(host_item);
    if (!host || !host->is_element()) return ItemNull;
    SourcePosC start = {}, end = {};
    if (!source_pos_from_item(start_item, &start)) return ItemNull;
    if (!source_pos_from_item(end_item, &end)) {
        source_pos_free(&start);
        return ItemNull;
    }
    DomBoundary first = {}, last = {};
    // use the render map, so decorations follow the same source path as editor selection.
    bool resolved = dom_engine_source_boundary(host, &start, &first) &&
                    dom_engine_source_boundary(host, &end, &last);
    source_pos_free(&start);
    source_pos_free(&end);
    if (!resolved) return ItemNull;
    return dom_transient_range_rects(host_item, first, last);
}

extern "C" Item dom_core_text_node_range_rects(Item host_item, Item text_item,
                                                  Item start_item, Item end_item) {
    DomNode* host = node_arg(host_item);
    DomNode* text = node_arg(text_item);
    if (!host || !text || !host->is_element() || !text->is_text()) return ItemNull;
    bool contained = false;
    for (DomNode* parent = text; parent; parent = parent->parent) {
        if (parent == host) { contained = true; break; }
    }
    int64_t start = it2i(start_item), end = it2i(end_item);
    if (!contained || start < 0 || end < start || end > UINT32_MAX) return ItemNull;
    DomBoundary first = {text, (uint32_t)start};
    DomBoundary last = {text, (uint32_t)end};
    return dom_transient_range_rects(host_item, first, last);
}

extern "C" Item dom_get_selection_for(Item doc_item) {
    DocState* state = state_for_document_item(doc_item, "dom_selection");
    if (!state) return ItemNull;
    if (!state->dom_selection) state->dom_selection = dom_selection_create(state);
    return js_object_for_selection(state->dom_selection);
}

extern "C" Item dom_create_range(void) {
    DocState* state = get_or_create_state();
    if (!state) {
        log_error("createRange: no document state");
        return ItemNull;
    }
    DomRange* r = dom_range_create(state);
    if (!r) return ItemNull;
    dom_range_link_into_state(state, r);
    return build_range_object(r);
}

extern "C" Item dom_create_live_range_from_boundaries(Item start_container,
                                                         int64_t start_offset,
                                                         Item end_container,
                                                         int64_t end_offset,
                                                         const char** out_exception) {
    if (out_exception) *out_exception = nullptr;
    if (start_offset < 0 || end_offset < 0) {
        if (out_exception) *out_exception = "IndexSizeError";
        return ItemNull;
    }

    DomNode* start_node = (DomNode*)dom_unwrap_element(start_container);
    DomNode* end_node = (DomNode*)dom_unwrap_element(end_container);
    if (!start_node || !end_node) {
        if (out_exception) *out_exception = "InvalidNodeTypeError";
        return ItemNull;
    }

    DocState* state = get_or_create_state();
    if (!state) {
        log_error("create_live_range_from_boundaries: no document state");
        if (out_exception) *out_exception = "InvalidStateError";
        return ItemNull;
    }

    DomRange* r = dom_range_create(state);
    if (!r) {
        if (out_exception) *out_exception = "InvalidStateError";
        return ItemNull;
    }

    const char* exc = nullptr;
    if (!dom_range_set_start(r, start_node, (uint32_t)start_offset, &exc) ||
        !dom_range_set_end(r, end_node, (uint32_t)end_offset, &exc)) {
        dom_range_release(r);
        if (out_exception) *out_exception = exc ? exc : "InvalidStateError";
        return ItemNull;
    }

    dom_range_link_into_state(state, r);
    return build_range_object(r);
}

extern "C" Item dom_get_selection(void) {
    DocState* state = get_or_create_state();
    if (!state) {
        log_error("getSelection: no document state");
        return ItemNull;
    }
    if (!state->dom_selection) {
        state->dom_selection = dom_selection_create(state);
    }
    return js_object_for_selection(state->dom_selection);
}
JS_FORWARD_ITEM(dom_wrap_range, (void* dom_range), js_object_for_range, ((DomRange*)dom_range))
JS_FORWARD_RETURN(bool, dom_is_range_object, (Item item), dom_item_is_range, (item))
JS_FORWARD_RETURN(bool, dom_is_selection_object, (Item item), dom_item_is_selection, (item))

JS_FORWARD_RETURN(void*, dom_unwrap_range, (Item item), range_from, (item))
JS_FORWARD_RETURN(void*, dom_unwrap_selection, (Item item), selection_from, (item))

// ============================================================================
// Global installation
// ============================================================================

// Trampoline so we can register getSelection as a global function with arity 0.
extern "C" Item dom_global_get_selection(void) {
    Item self = dom_realm_receiver();
    void* foreign = dom_get_foreign_doc(self);
    if (foreign && dom_doc_has_browsing_context(foreign)) {
        void* prev = dom_swap_active_document(foreign);
        Item selection = dom_get_selection();
        dom_restore_active_document(prev);
        return selection;
    }
    return dom_get_selection();
}

static Item js_bound_document_get_selection(Item env_item) {
    JS_ENV_UNPACK(env, env_item);
    DomDocument* doc = env ? (DomDocument*)(uintptr_t)env[0].item : nullptr;
    if (!doc || !dom_doc_has_browsing_context(doc)) return ItemNull;
    void* prev = dom_swap_active_document(doc);
    Item selection = dom_get_selection();
    dom_restore_active_document(prev);
    return selection;
}

extern "C" Item dom_get_selection_function_for_document(void* doc) {
    Item* env = js_alloc_env(1);
    if (!env) return dom_realm_new_function(dom_global_get_selection);
    env[0] = (Item){.item = (uint64_t)(uintptr_t)doc};
    return js_new_native_closure(js_bound_document_get_selection, 0, env, 1);
}


// ----------------------------------------------------------------------------
// Phase 8D: selectionchange event bridge
// ----------------------------------------------------------------------------
// Called from radiant/dom_range.cpp's notify_selection_changed() (a weak
// symbol) after every spec mutation funneled through StateStore/DOM selection
// facade writers.
// Per the WHATWG HTML "selectionchange" task: coalesce multiple synchronous
// mutations into a single async dispatch, fire on the document.
static Item _wpt_selectionchange_fire(Item this_val, Item* args, int argc) {
    (void)this_val; (void)args; (void)argc;
    DomDocument* doc = (DomDocument*)dom_get_document();
    if (!doc || !doc->state) return ItemNull;
    DocState* state = doc->state;
    if (!state->selectionchange_pending) return ItemNull;
    state->selectionchange_pending = false;
    state->selection_event_seq = state->selection_mutation_seq;
    RootFrame roots(2);
    Rooted<Item> event_root(roots, js_create_event("selectionchange",
        /*bubbles=*/false, /*cancelable=*/false));
    // The document wrapper allocates after Event construction; retain the
    // queued selectionchange Event until dispatch takes its own exact roots.
    Rooted<Item> document_root(roots, js_get_document_object_value());
    dom_dispatch_event(document_root.get(), event_root.get());
    return ItemNull;
}
JS_FORWARD_ITEM(dom_flush_selectionchange, (Item this_val, Item* args, int argc), _wpt_selectionchange_fire, (this_val, args, argc))

extern "C" void dom_queue_selectionchange(DomSelection* sel) {
    if (!sel || !sel->state) return;
    // Native-only documents retain selection state but have no JS event-loop
    // capsule.  Do not dereference context-local JS roots to synthesize an
    // event that no document runtime can receive.
    if (!js_active_runtime_state) return;
    if (!js_input || !js_input->pool) return;
    DocState* state = sel->state;
    // Coalesce before touching the document runtime. In tight DOM-only loops
    // (e.g. WPT collapse), repeated dom_set_document() dominates runtime.
    if (state->selectionchange_pending) return;

    DomBoundary anchor = dom_selection_anchor_boundary(sel);
    DomBoundary focus = dom_selection_focus_boundary(sel);
    DomDocument* doc = nullptr;
    if (anchor.node) doc = dom_node_ancestor_document(anchor.node);
    if (!doc && focus.node) doc = dom_node_ancestor_document(focus.node);
    if (!doc) doc = (DomDocument*)dom_get_document();
    if (!js_doc_runtime_enter_if_needed(doc)) return;
    state->selectionchange_pending = true;
    Item cb = js_new_native_this_span_function(_wpt_selectionchange_fire);
    dom_schedule_task(cb);
}

// ----------------------------------------------------------------------------
// Phase 8E: per-text-control selectionchange dispatch
// ----------------------------------------------------------------------------
// Called from radiant/text_control.cpp after every programmatic selection
// mutation on an <input>/<textarea> (e.g. setSelectionRange, value setter,
// editing). Coalesces per-element in DOM-owned task state and drains the
// whole pending list in a single setTimeout(0) callback.
static Item _tc_selectionchange_drain(Item this_val, Item* args, int argc) {
    (void)this_val; (void)args; (void)argc;
    DomDocument* doc = (DomDocument*)dom_get_document();
    if (!js_doc_runtime_enter_if_needed(doc)) return ItemNull;
    DocState* state = get_or_create_state();
    if (!state) {
        return ItemNull;
    }
    DomElement* head = state->tc_selectionchange_head;
    state->tc_selectionchange_head = nullptr;
    state->tc_selectionchange_drain_scheduled = false;
    while (head) {
        DomStyleRareExt* task_state = head->rare_ext;
        DomElement* next = task_state ? task_state->selectionchange_event_next : nullptr;
        if (task_state) {
            task_state->selectionchange_event_next = nullptr;
            task_state->selectionchange_event_pending = false;
        }
        // The text-control selection writer can be nested inside the native
        // anchor/focus transition. Dispatch at this checkpoint so `onselect`
        // reads one committed selection rather than re-entering that writer.
        Item select_ev = js_create_event("select", /*bubbles=*/true,
                                         /*cancelable=*/false);
        dom_dispatch_event(dom_wrap_element(head), select_ev);
        // Per HTML, selectionchange on text controls fires on the element
        // AND is observable at document. Spec says bubbles=false but two
        // separate dispatches; we use bubbles=true to deliver both with a
        // single event whose .target remains the element — observably
        // equivalent for all WPT tests we exercise.
        Item ev = js_create_event("selectionchange", /*bubbles=*/true,
                                  /*cancelable=*/false);
        dom_dispatch_event(dom_wrap_element(head), ev);
        dom_node_unpin(head->doc, dom_node_ref((DomNode*)head),
                       DOM_NODE_PIN_EVENT_QUEUE);
        head = next;
    }
    // All selectionchange callbacks for this checkpoint have returned; nodes
    // whose final queue pin was released may now be recycled together.
    dom_retire_sweep(doc);
    return ItemNull;
}

extern "C" void dom_queue_textcontrol_selectionchange(DomElement* elem) {
    if (!elem) return;
    if (!elem->form_storage()) return;
    if (!js_active_runtime_state) return;
    if (!js_input || !js_input->pool) return;
    DomDocument* doc = elem->doc;
    if (!js_doc_runtime_enter_if_needed(doc)) {
        return;
    }
    DocState* state = get_or_create_state();
    if (!state) {
        return;
    }
    DomStyleRareExt* task_state = elem->ensure_rare_ext();
    if (!task_state) {
        return;
    }
    if (task_state->selectionchange_event_pending) {
        return;
    }
    DomNodeRef pending_ref = dom_node_ref((DomNode*)elem);
    if (!doc || !dom_node_ref_validate(doc, pending_ref) ||
        !dom_node_pin(doc, pending_ref, DOM_NODE_PIN_EVENT_QUEUE)) {
        return;
    }
    task_state->selectionchange_event_pending = true;
    task_state->selectionchange_event_next = lam::up(state->tc_selectionchange_head);
    state->tc_selectionchange_head = elem;
    if (state->tc_selectionchange_drain_scheduled) {
        return;
    }
    state->tc_selectionchange_drain_scheduled = true;
    Item cb = js_new_native_this_span_function(_tc_selectionchange_drain);
    dom_schedule_task(cb);
}

extern "C" void dom_selection_reset(void) {
    // DOM3: cached jube prototypes/method Items seed off this runtime's global
    // constructors; drop them so the next runtime re-seeds against fresh globals.
    jube_interface_runtime_reset();

    // Native lifetime is owned by the per-document DocState. Walk the
    // current document's live ranges, drop our JS-side retain, and clear
    // host_wrapper back-pointers so a fresh document starts clean.
    DomDocument* doc = (DomDocument*)dom_get_document();
    if (!doc || !doc->state) return;
    DocState* state = doc->state;
    DomElement* pending = state->tc_selectionchange_head;
    while (pending) {
        DomStyleRareExt* task_state = pending->rare_ext;
        DomElement* next = task_state ? task_state->selectionchange_event_next : nullptr;
        if (task_state) {
            task_state->selectionchange_event_next = nullptr;
            task_state->selectionchange_event_pending = false;
        }
        dom_node_unpin(pending->doc, dom_node_ref((DomNode*)pending),
                       DOM_NODE_PIN_EVENT_QUEUE);
        pending = next;
    }
    state->tc_selectionchange_head = nullptr;
    state->tc_selectionchange_drain_scheduled = false;
    DomRange* r = state->live_ranges;
    while (r) {
        DomRange* next = r->next;
        if (r->host_wrapper) {
            // Native selection ranges also live in this list but have no JS retain;
            // only a materialized wrapper pairs with build_range_object's retain.
            heap_unregister_gc_root(&r->host_wrapper_root);
            r->host_wrapper_root = 0;
            r->host_wrapper = nullptr;
            dom_range_release(r);
        }
        r = next;
    }
    if (state->dom_selection) {
        heap_unregister_gc_root(&state->dom_selection->host_wrapper_root);
        state->dom_selection->host_wrapper_root = 0;
        state->dom_selection->host_wrapper = nullptr;
    }
}
