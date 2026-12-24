/**
 * dom_events.cpp — DOM Event System for Lambda JS Runtime
 *
 * Implements the EventTarget interface (addEventListener, removeEventListener,
 * dispatchEvent) with full 3-phase propagation (capture → target → bubble).
 *
 * Listener storage: simple flat array of {key, listeners} entries keyed by
 * DomNode pointer. Avoids modifying the DomNode struct.
 */

#include "dom_event_host.h"
#include "dom_websocket.h"
#include "dom_events.h"
#include "dom_platform.h"
#include "dom_core.h"
#include "realm/dom_realm.h"
#include "dom_engine.h"
#include "dom.h"
#include "dom_selection.h"
#include "../js/js_runtime.h"
#include "../js/js_runtime_internal.hpp"
#include "../js/js_runtime_state.hpp"
#include "../js/js_class.h"
#include "../js/js_builtin_catalog.hpp"
#include "../js/js_function.hpp"
#include "lambda/lambda.h"
#include "../lambda-data.hpp"
#include "../lambda.hpp"
#include "../jube/jube_registry.h"
#include "../runtime/gc/gc_heap.h"
#include "../runtime/lambda-number-runtime.hpp"
#include "../module/radiant/radiant_dom_bridge.hpp"
#include "lib/log.h"
#include "lib/mem.h"
#include "lib/mem_grow.hpp"
#include "lib/hashmap.h"
#include "lib/hashmap_typed.hpp"
#include "lib/str.h"
#include "lib/strbuf.h"
#include "lib/url.h"
#include "lambda/input/css/dom_node.hpp"
#include "lambda/input/css/dom_element.hpp"
#include "lambda/input/css/dom_lifecycle.hpp"
#include "lambda/core/well_known_markup_names.h"
#include "radiant/form_controls.hpp"

#include <cstring>
#include <cmath>

extern Item js_make_number(double d);

struct EventContext;
Item dom_dispatch_resource_event(void* element, const char* type) {
    if (!element || !type) return ItemNull;
    RootFrame roots(2);
    Rooted<Item> event(roots, js_create_native_event(type, false, false));
    Rooted<Item> target(roots, dom_wrap_element((DomElement*)element));
    return dom_dispatch_event(target.get(), event.get());
}

extern "C" bool dom_engine_author_template_event_live(const char* event_name);
extern "C" void dom_engine_dispatch_author_template_participant(void* dom_node,
                                                               Item event,
                                                               const char* event_name);

// Forward decls used by Event helpers below (signatures from js_runtime.h /
// dom.h, declared here under extern "C" to avoid header coupling).
extern __thread EvalContext* context;

// Shared form-control classification used by requestSubmit/reset helpers.
extern "C" const char* dom_input_type_lower(void* dom_elem);
extern "C" bool dom_navigate_submit_target(const char* target_name, const char* url);
extern "C" Item dom_check_validity_bridge(Item elem_item);
extern "C" Item radiant_dom_element_operation(Item elem_item,
                                                JubeDomElementOperation operation,
                                                Item* args, int argc);
// Append `text` to `sb` using the HTML application/x-www-form-urlencoded
// serializer. Encoding straight into the buffer avoids the allocate-copy-free
// round trip the per-field url_encode_component() calls used to pay. This is
// also the spec's serializer, which encodes U+0020 as '+' — encodeURIComponent
// rules (%20, and ! ~ ' ( ) left literal) are not what a form submission emits.
static void dom_append_form_encoded(StrBuf* sb, const char* text, size_t len) {
    if (!sb || !text || len == 0) return;
    size_t need = url_encode_measure(text, len, URL_KEEP_FORM, true, NULL);
    if (!strbuf_ensure_cap(sb, sb->length + need + 1)) return;
    sb->length += url_encode_write(text, len, URL_KEEP_FORM, true, sb->str + sb->length);
    sb->str[sb->length] = '\0';
}

static void dom_append_form_field(StrBuf* output, Item string) {
    if (get_type_id(string) != LMD_TYPE_STRING) return;
    String* text = it2s(string);
    size_t start = 0;
    for (size_t index = 0; index < text->len; index++) {
        char byte = text->chars[index];
        if (byte != '\r' && byte != '\n') continue;
        // Normalize line endings only for navigation. Event data retains the original value.
        dom_append_form_encoded(output, text->chars + start, index - start);
        strbuf_append_str(output, "%0D%0A");
        if (byte == '\r' && index + 1 < text->len && text->chars[index + 1] == '\n') index++;
        start = index + 1;
    }
    dom_append_form_encoded(output, text->chars + start, text->len - start);
}

static Item dom_write_submit_query(StrBuf* query, Item entries) {
    RootFrame roots(3);
    Rooted<Item> list(roots, entries), name(roots, ItemNull), value(roots, ItemNull);
    strbuf_append_char(query, '?');
    int64_t len = js_array_length(list.get());
    for (int64_t i = 0; i < len; i++) {
        Item pair = js_elements_get_int(list.get(), i);
        if (get_type_id(pair) != LMD_TYPE_ARRAY || js_array_length(pair) < 2) continue;
        name.set(js_elements_get_int(pair, 0));
        value.set(js_elements_get_int(pair, 1));
        if (js_class_id(value.get()) == JS_CLASS_FILE) {
            value.set(dom_realm_get_cstr(value.get(), "name"));
            JS_RETURN_IF_ERROR(value.get());
        }
        if (query->length > 1) strbuf_append_char(query, '&');
        dom_append_form_field(query, name.get());
        strbuf_append_char(query, '=');
        dom_append_form_field(query, value.get());
    }
    return make_js_undefined();
}

static const char* dom_form_submit_attr(DomElement* form, DomElement* submitter,
                                        const char* form_attr, const char* submitter_attr) {
    const char* value = submitter ? submitter->get_attribute(submitter_attr) : nullptr;
    return value ? value : form->get_attribute(form_attr);
}

static Item dom_form_target(DomElement* form, DomElement* submitter) {
    const char* name = dom_form_submit_attr(form, submitter, "target", "formtarget");
    if (!name && form->doc && form->doc->root) {
        DomNode* root = form->doc->root;
        for (DomNode* node = root; node; node = dom_source_next_in_tree(root, node)) {
            DomElement* element = node->as_element();
            if (!dom_element_is_html_tag(element, MARKUP_NAME_BASE)) continue;
            name = element->get_attribute("target");
            if (name) break;
        }
    }
    if (name && strpbrk(name, "\t\n\r") && strchr(name, '<')) name = "_blank";
    return make_string_item(name && *name ? name : "_self");
}

static Item dom_form_action_url(DomElement* form, DomElement* submitter, Item entries) {
    if (!form->doc) return ItemNull;
    const char* action = dom_form_submit_attr(form, submitter, "action", "formaction");
    // An explicitly empty action defaults to the document URL even with a base element.
    Url* parsed = action && *action ? dom_document_resolve_url(form->doc, action)
        : url_clone(form->doc->url);
    if (!parsed) return ItemNull;
    if (!url_is_valid(parsed)) {
        url_destroy(parsed);
        return ItemNull;
    }

    UrlScheme scheme = url_get_scheme(parsed);
    bool replace_query = get_type_id(entries) == LMD_TYPE_ARRAY &&
        (scheme == URL_SCHEME_HTTP || scheme == URL_SCHEME_HTTPS ||
         scheme == URL_SCHEME_FILE || scheme == URL_SCHEME_DATA);
    Item result = ItemNull;
    if (replace_query) {
        StrBuf* query = strbuf_new_cap(128);
        if (query) {
            result = dom_write_submit_query(query, entries);
            if (!item_is_error(result)) {
                result = ItemNull;
                if (url_set_search(parsed, query->str) == URL_OK) {
                    String* href = url_construct_href(parsed);
                    if (href) {
                        result = make_string_item(href->chars, href->len);
                        url_free_string(href);
                    }
                }
            }
            strbuf_free(query);
        }
    } else {
        const char* href = url_get_href(parsed);
        if (href) result = make_string_item(href);
    }
    url_destroy(parsed);
    return result;
}

extern "C" Item dom_core_form_get_url(Item form, Item submitter, Item entries) {
    DomNode* target = (DomNode*)dom_unwrap_element(form);
    DomNode* button = (DomNode*)dom_unwrap_element(submitter);
    DomElement* element = target ? target->as_element() : nullptr;
    return dom_element_is_html_tag(element, MARKUP_NAME_FORM)
        ? dom_form_action_url(element, button ? button->as_element() : nullptr, entries) : ItemNull;
}

extern "C" Item dom_core_form_submit_target(Item form, Item submitter) {
    DomNode* target = (DomNode*)dom_unwrap_element(form);
    DomNode* button = (DomNode*)dom_unwrap_element(submitter);
    DomElement* element = target ? target->as_element() : nullptr;
    return dom_element_is_html_tag(element, MARKUP_NAME_FORM)
        ? dom_form_target(element, button ? button->as_element() : nullptr) : js_name_item("_self");
}

static Item dom_run_form_submission(DomElement* form, DomElement* submitter) {
    if (!form || !dom_node_is_connected(form)) return make_js_undefined();

    RootFrame roots(3);
    Rooted<Item> entries(roots, dom_form_submit_entries(form, submitter));
    JS_RETURN_IF_ERROR(entries.get());
    if (get_type_id(entries.get()) != LMD_TYPE_ARRAY) return make_js_undefined();

    // Listeners can change the action, method, target, or dialog ancestor.
    const char* method = dom_form_submission_method(form, submitter);
    if (strcmp(method, "dialog") == 0) {
        Item closed = dom_form_close_dialog(form, submitter);
        return item_is_error(closed) ? closed : make_js_undefined();
    }

    Rooted<Item> target(roots, dom_form_target(form, submitter));
    Rooted<Item> url(roots, dom_form_action_url(form, submitter,
        strcmp(method, "get") == 0 ? entries.get() : ItemNull));
    JS_RETURN_IF_ERROR(url.get());
    if (get_type_id(url.get()) == LMD_TYPE_STRING)
        dom_navigate_submit_target(fn_to_cstr(target.get()), fn_to_cstr(url.get()));
    return make_js_undefined();
}

static void event_apply_new_target_prototype(Item event) {
    Item new_target = js_get_new_target();
    TypeId nt_type = get_type_id(new_target);
    if (nt_type == LMD_TYPE_MAP || nt_type == LMD_TYPE_FUNC) {
        Item proto = dom_realm_get_cstr(new_target, "prototype");
        TypeId proto_type = get_type_id(proto);
        if (proto_type == LMD_TYPE_MAP || proto_type == LMD_TYPE_FUNC ||
            proto_type == LMD_TYPE_ARRAY || proto_type == LMD_TYPE_ELEMENT) {
            dom_event_host_set_prototype_override(event, proto);
        }
    }
}

// Event timestamps share the document-relative performance clock. Spec
// requires that `timeStamp` is directly comparable with performance.now().
// The value is clamped to 5 microsecond resolution per HR-Time / WPT
// `Event-timestamp-safe-resolution` (timing-attack hardening).
static double event_now_ms() {
    double ms = js_performance_now_ms();
    // clamp to 5us = 0.005ms resolution
    return floor(ms / 0.005) * 0.005;
}

static Item event_exception_message(Item err) {
    Item msg = err;
    if (get_type_id(err) == LMD_TYPE_MAP) {
        Item m = dom_realm_get_name(err, "message");
        if (get_type_id(m) == LMD_TYPE_STRING) msg = m;
        else msg = js_to_string(err);
    } else if (get_type_id(err) != LMD_TYPE_STRING) {
        msg = js_to_string(err);
    }
    if (item_is_error(msg)) {
        (void)js_error_lane_payload(msg);
        msg = js_name_item("<error while formatting exception>");
    }
    return msg;
}

static void log_event_exception_detail(const char* source, const char* type, Item err) {
    // Online pages often expose unsupported DOM APIs inside event callbacks; log
    // the thrown message so the compatibility ledger can name the missing API.
    Item msg = event_exception_message(err);
    if (get_type_id(msg) == LMD_TYPE_STRING) {
        String* s = it2s(msg);
        log_error("%s for '%s' threw: %.*s; continuing dispatch",
            source ? source : "event callback", type ? type : "", s ? (int)s->len : 0, s ? s->chars : "");
    }
    else {
        log_error("%s for '%s' threw item type=%d; continuing dispatch",
            source ? source : "event callback", type ? type : "", get_type_id(msg));
    }
}

// Report an exception thrown by an event listener / handler to
// `window.onerror` (HTML spec: report exception). Best-effort: if
// onerror is not a function, just swallow.
static void report_exception_to_window_onerror(Item err, const char* type) {
    Item global = dom_realm_global();
    if (global.item == 0) return;
    Item onerr = dom_realm_get_name(global, "onerror");
    if (!dom_realm_is_callable(onerr)) return;
    Item msg = event_exception_message(err);
    Item args[5] = { msg, ItemNull, (Item){.item = b2it(false)}, (Item){.item = b2it(false)}, err };
    Item onerror_result = dom_realm_call(onerr, global, args, 5);
    if (item_is_error(onerror_result)) (void)js_error_lane_payload(onerror_result);
    (void)type;
}

extern "C" DomElement* dom_find_form_owner(void* control_ptr) {
    return radiant_form_owner((DomElement*)control_ptr);
}

extern "C" bool dom_is_submit_button(void* elem_ptr) {
    return radiant_form_is_submit_button((DomElement*)elem_ptr);
}

extern "C" bool dom_is_reset_button(void* elem_ptr) {
    return radiant_form_is_reset_button((DomElement*)elem_ptr);
}

static Item dom_resolve_request_submitter(DomElement* form, Item submitter_item,
                                         DomElement** out_submitter) {
    *out_submitter = nullptr;
    TypeId st = get_type_id(submitter_item);
    if (!submitter_item.item || st == LMD_TYPE_UNDEFINED || st == LMD_TYPE_NULL) {
        return make_js_undefined();
    }

    DomNode* node = (DomNode*)dom_unwrap_element(submitter_item);
    DomElement* submitter = node && node->node_type == DOM_NODE_ELEMENT ? node->as_element() : nullptr;
    if (!dom_is_submit_button(submitter)) {
        return dom_raise_type_error("requestSubmit submitter must be a submit button");
    }

    DomElement* owner = dom_find_form_owner(submitter);
    if (owner != form) {
        return dom_raise_exception("NotFoundError",
            "requestSubmit submitter is not owned by this form");
    }
    *out_submitter = submitter;
    return make_js_undefined();
}

static bool dom_should_validate_submit(DomElement* form, DomElement* submitter) {
    if (form && form->has_attribute("novalidate")) return false;
    if (submitter && submitter->has_attribute("formnovalidate")) return false;
    return true;
}

class FormSubmissionEvents {
public:
    explicit FormSubmissionEvents(DomElement* form) : form_(form) {
        form_->rare_ext->form_firing_submission_events = true;
    }
    ~FormSubmissionEvents() { form_->rare_ext->form_firing_submission_events = false; }
private:
    DomElement* form_;
};

static Item dom_form_prepare_submission(Item form_item, DomElement* form,
                                        Item submitter_item, DomElement* submitter,
                                        bool engine_activation) {
    if (!dom_element_is_html_tag(form, MARKUP_NAME_FORM) || !dom_node_is_connected(form))
        return (Item){.item = ITEM_FALSE};
    DomStyleRareExt* state = form->ensure_rare_ext();
    if (!state) return ItemError;
    if (state->form_constructing_entries || state->form_firing_submission_events)
        return (Item){.item = ITEM_FALSE};
    RootFrame roots(2);
    Rooted<Item> target(roots, form_item), button(roots, submitter_item);
    FormSubmissionEvents events(form);
    DomDocument* document = form->doc;
    dom_form_mark_user_validity(form);
    if (dom_should_validate_submit(form, submitter)) {
        Item valid = engine_activation ? dom_engine_check_validity(target.get())
            : dom_check_validity_bridge(target.get());
        JS_RETURN_IF_ERROR(valid);
        if (!js_is_truthy(valid)) return (Item){.item = ITEM_FALSE};
    }
    Item allowed = engine_activation ? dom_engine_submit_event(target.get(), button.get())
        : dom_dispatch_form_submit_event(target.get(), submitter ? button.get() : ItemNull);
    JS_RETURN_IF_ERROR(allowed);
    return (Item){.item = b2it(allowed.item == ITEM_TRUE &&
        form->doc == document && dom_node_is_connected(form))};
}

extern "C" Item dom_core_form_prepare_submit(Item form, Item submitter) {
    DomNode* form_node = (DomNode*)dom_unwrap_element(form);
    DomNode* submitter_node = (DomNode*)dom_unwrap_element(submitter);
    return dom_form_prepare_submission(form, form_node ? form_node->as_element() : nullptr,
        submitter, submitter_node ? submitter_node->as_element() : nullptr, true);
}

extern "C" Item dom_form_submit_bridge(Item form_item) {
    RootFrame roots(1);
    Rooted<Item> target(roots, form_item);
    DomNode* node = (DomNode*)dom_unwrap_element(target.get());
    DomElement* form = node && node->node_type == DOM_NODE_ELEMENT ? node->as_element() : nullptr;
    if (!dom_element_is_html_tag(form, MARKUP_NAME_FORM)) {
        return make_js_undefined();
    }

    // submit() intentionally bypasses validation and the cancelable submit event;
    // requestSubmit() below keeps those checks before entering this shared submission path.
    return dom_run_form_submission(form, nullptr);
}

extern "C" Item dom_form_request_submit_bridge(Item form_item, Item submitter_item) {
    RootFrame roots(2);
    Rooted<Item> form_root(roots, form_item), submitter_root(roots, submitter_item);
    DomNode* node = (DomNode*)dom_unwrap_element(form_root.get());
    DomElement* form = node && node->node_type == DOM_NODE_ELEMENT ? node->as_element() : nullptr;
    if (!dom_element_is_html_tag(form, MARKUP_NAME_FORM)) {
        return make_js_undefined();
    }

    DomElement* submitter = nullptr;
    JS_RETURN_IF_ERROR(dom_resolve_request_submitter(form, submitter_root.get(), &submitter));
    JS_ASSIGN_OR_RETURN(submit_ok, dom_form_prepare_submission(form_root.get(), form,
        submitter_root.get(), submitter, false));
    if (submit_ok.item == ITEM_FALSE) return make_js_undefined();

    return dom_run_form_submission(form, submitter);
}

// ============================================================================
// Event listener storage
// ============================================================================

struct EventListener {
    char*   type;       // event type string (owned copy)
    uint64_t* callback_root; // stable GC root for function/object callback
    uint64_t* signal_root;   // stable GC root for AbortSignal, when present
    void* gc_owner;    // wrapper-traced native target, otherwise external roots
    uint64_t order;     // registration order, including on<type> handlers
    bool    capture;    // capture phase listener
    bool    once;       // remove after first invocation
    bool    passive;    // passive listener (cannot preventDefault)
    bool    is_idl_handler; // on<type> handler, not an addEventListener entry
    bool    removed;    // tombstone — set when removed during dispatch
};

// per-node listener list
struct NodeListeners {
    EventListener* items;
    int count;
    int capacity;
};

// flat array mapping void* keys → NodeListeners
struct NodeListenerEntry {
    void* key;
    DomDocument* owner_doc;
    DomNodeRef node_ref;
    uint64_t* target_root;
    NodeListeners listeners;
};

struct EventTargetIndexEntry {
    void* key;
    int slot;
};
typedef TypedHashMap<EventTargetIndexEntry,
    HashMapPointerMemberKeyOps<EventTargetIndexEntry, &EventTargetIndexEntry::key>>
    EventTargetIndexMap;

struct EventTypeCountEntry {
    const char* type;
    int count;
};

static void event_type_count_entry_free(void* item) {
    EventTypeCountEntry* entry = (EventTypeCountEntry*)item;
    if (entry && entry->type) mem_free((void*)entry->type);
}

typedef TypedHashMap<EventTypeCountEntry,
    HashMapCStrMemberKeyOps<EventTypeCountEntry, &EventTypeCountEntry::type>,
    event_type_count_entry_free> EventTypeCountMap;

// DOM listener registration is semantic realm state. The state capsule is
// entered once at a JS/host boundary; all dispatch and lookup code below then
// uses ordinary owner-thread loads/stores, never a lock or atomic operation.
struct JsDomEventRuntimeState {
    NodeListenerEntry* entries = nullptr;
    int entry_count = 0;
    int entry_capacity = 0;
    struct hashmap* entry_index = nullptr;
    struct hashmap* type_counts = nullptr;
    uint64_t registration_order = 0;
};

static void dom_event_capsule_destroy(void* capsule);
static const ContextCapsuleOps dom_event_capsule_ops = {
    "js-dom-events", CONTEXT_CAPSULE_LIFETIME_REALM, sizeof(JsDomEventRuntimeState),
    NULL, NULL, dom_event_capsule_destroy
};

static JsDomEventRuntimeState* dom_event_runtime_state_get() {
    return (JsDomEventRuntimeState*)context_capsule(context, CONTEXT_CAPSULE_DOM_EVENT);
}

static bool dom_event_runtime_state_ensure() {
    if (!js_active_runtime_state) return false;
    JsDomEventRuntimeState* state = (JsDomEventRuntimeState*)context_capsule_ensure(
        context, CONTEXT_CAPSULE_DOM_EVENT, &dom_event_capsule_ops);
    if (!state) return false;
    return true;
}

// These aliases retain the compact legacy implementation while each expands
// to a direct field of the already-bound context-local capsule.
#define dom_event_rt_state ((JsDomEventRuntimeState*)context_capsule(context, CONTEXT_CAPSULE_DOM_EVENT))
#define _entries (dom_event_rt_state->entries)
#define _entry_count (dom_event_rt_state->entry_count)
#define _entry_capacity (dom_event_rt_state->entry_capacity)
#define _entry_index (dom_event_rt_state->entry_index)
#define _type_counts (dom_event_rt_state->type_counts)
#define _event_registration_order (dom_event_rt_state->registration_order)

// sentinel pointers for non-element targets
static const int _window_sentinel = 0;
static const int _document_sentinel = 0;
JS_FORWARD_STATIC_EXPRESSION(Item, event_listener_root_item, (uint64_t* root), (root ? (Item){.item = *root} : ItemNull))

// native GC owners trace stable slots; ordinary DOM listeners retain external roots.
static uint64_t* event_listener_slot(Item value, void* gc_owner) {
    if (!gc_owner) return heap_gc_root_slot_new(value.item);
    auto* slot = (uint64_t*)mem_calloc(1, sizeof(uint64_t), MEM_CAT_JS_RUNTIME);
    if (slot) *slot = value.item;
    return slot;
}

static void event_listener_release_roots(EventListener* listener) {
    if (!listener) return;
    if (listener->callback_root) {
        heap_unregister_gc_root(listener->callback_root);
        mem_free(listener->callback_root);
        listener->callback_root = nullptr;
    }
    if (listener->signal_root) {
        heap_unregister_gc_root(listener->signal_root);
        mem_free(listener->signal_root);
        listener->signal_root = nullptr;
    }
}

static bool dom_event_is_document_target(Item target) {
    if (is_virtual_container_type_id(get_type_id(target)) &&
            virtual_host_type(target)) {
        // D9.5.5: document identity follows carrier-neutral host metadata;
        // DOM Node-family wrappers are Velmt rather than VMap.
        const JubeTypeDef* type = jube_find_type_by_host_type(
            virtual_host_type(target));
        if (type && type->name) {
            return strcmp(type->name, "document") == 0 ||
                   strcmp(type->name, "foreign_document") == 0;
        }
    }
    Item current_doc = js_get_document_object_value();
    return target.item != ITEM_NULL && target.item == current_doc.item;
}

// get the key pointer for a target item
static void* get_event_target_key(Item target) {
    // Document wrappers are host virtual carriers; key them through the
    // registry so listener storage follows host types.
    if (dom_event_is_document_target(target)) {
        return (void*)&_document_sentinel;
    }
    // check for DOM node
    void* node = dom_unwrap_element(target);
    if (node) return node;
    // If target IS the global (window) object, key on the window sentinel so
    // that addEventListener on window and dispatch through the path agree.
    {
        Item global = dom_realm_global();
        if (target.item != 0 && target.item == global.item) {
            return (void*)&_window_sentinel;
        }
    }
    // Plain JS object EventTarget — key on the object pointer itself so
    // each `new EventTarget()` instance has its own listener list.
    TypeId tid = get_type_id(target);
    if (tid == LMD_TYPE_MAP || tid == LMD_TYPE_VMAP) {
        return (void*)target.container;
    }
    // fallback: treat as window
    return (void*)&_window_sentinel;
}

static DomGcEventOwner* event_gc_owner(Item target) {
    DomGcEventOwner* owner = dom_broadcast_channel_event_owner(target);
    return owner ? owner : dom_websocket_event_owner(target);
}

static void event_gc_owner_changed(void* data) {
    auto* owner = (DomGcEventOwner*)data;
    if (owner && owner->listeners_changed) owner->listeners_changed(owner);
}

static bool event_target_needs_root(Item target, void* key, DomNodeRef node_ref) {
    if (!key || node_ref.address ||
        key == (void*)&_window_sentinel || key == (void*)&_document_sentinel) {
        return false;
    }
    if (dom_unwrap_element(target) || event_gc_owner(target)) return false;
    TypeId type = get_type_id(target);
    return type == LMD_TYPE_MAP || type == LMD_TYPE_VMAP;
}

static int find_listener_entry_slot(void* key) {
    // Reading an event handler can precede the first listener registration.
    JsDomEventRuntimeState* state = dom_event_runtime_state_get();
    if (!key || !state) return -1;
    if (state->entry_index) {
        EventTargetIndexEntry lookup = {key, -1};
        const EventTargetIndexEntry* found = EventTargetIndexMap::get(state->entry_index, lookup);
        if (found && found->slot >= 0 && found->slot < state->entry_count) {
            return found->slot;
        }
        return -1;
    }
    for (int i = 0; i < state->entry_count; i++) {
        if (state->entries[i].key == key) return i;
    }
    return -1;
}

static bool index_listener_entry(void* key, int slot) {
    if (!_entry_index) {
        _entry_index = EventTargetIndexMap::create(16);
        if (_entry_index) {
            for (int i = 0; i < _entry_count; i++) {
                EventTargetIndexEntry existing = {_entries[i].key, i};
                EventTargetIndexMap::set(_entry_index, existing);
            }
        }
    }
    if (!_entry_index) return false;
    EventTargetIndexEntry entry = {key, slot};
    EventTargetIndexMap::set(_entry_index, entry);
    if (EventTargetIndexMap::oom(_entry_index)) {
        EventTargetIndexMap::destroy(_entry_index);
        _entry_index = nullptr;
        return false;
    }
    return true;
}

static NodeListeners* get_or_create_listeners(void* key, DomDocument* owner_doc,
                                              DomNodeRef node_ref, Item target) {
    int existing_slot = find_listener_entry_slot(key);
    if (existing_slot >= 0) {
        NodeListenerEntry* existing = &_entries[existing_slot];
        if (!existing->target_root && event_target_needs_root(target, key, node_ref)) {
            // A raw GC-container key can otherwise dangle and alias a reused allocation.
            existing->target_root = heap_gc_root_slot_new(target.item);
            if (!existing->target_root) return nullptr;
        }
        return &existing->listeners;
    }

    // grow if needed
    if (_entry_count >= _entry_capacity) {
        int old_capacity = _entry_capacity;
        if (!lam::mem_grow_array(&_entries, &_entry_capacity,
                _entry_count + 1, 16, MEM_CAT_JS_RUNTIME)) return nullptr;
        memset(_entries + old_capacity, 0,
               (size_t)(_entry_capacity - old_capacity) *
                   sizeof(NodeListenerEntry));
    }

    int new_slot = _entry_count++;
    NodeListenerEntry* entry = &_entries[new_slot];
    entry->key = key;
    entry->owner_doc = owner_doc;
    entry->node_ref = node_ref;
    if (event_target_needs_root(target, key, node_ref)) {
        // Listener indices retain plain EventTargets for the document epoch;
        // without this root the pointer key can outlive its GC allocation.
        entry->target_root = heap_gc_root_slot_new(target.item);
        if (!entry->target_root) {
            _entry_count--;
            memset(entry, 0, sizeof(*entry));
            return nullptr;
        }
    }
    if (owner_doc && node_ref.address) {
        // Listener tables live outside the DOM tree and may survive removal;
        // the event-queue pin closes that native lifetime edge until reset.
        dom_node_pin(owner_doc, node_ref, DOM_NODE_PIN_EVENT_QUEUE);
    }
    // The slot, rather than the relocatable NodeListenerEntry address, is indexed.
    (void)index_listener_entry(key, new_slot);
    return &entry->listeners;
}

static NodeListeners* find_listeners(void* key) {
    int slot = find_listener_entry_slot(key);
    return slot >= 0 ? &_entries[slot].listeners : nullptr;
}

// The cascade decides once whether any JS listener can observe this event.
// Counts include IDL attributes and are decremented at tombstoning time, so a
// removed or once listener never keeps a later dispatch on the slow path.
static void note_listener_type(const char* type, int delta) {
    // an empty event type is valid and must remain visible to the dispatch index.
    if (!type || delta == 0) return;
    if (!_type_counts && delta > 0) {
        _type_counts = EventTypeCountMap::create(16);
    }
    if (!_type_counts) return;
    EventTypeCountEntry lookup = {type, 0};
    const EventTypeCountEntry* found = EventTypeCountMap::get(_type_counts, lookup);
    int old_count = found ? found->count : 0;
    int new_count = old_count + delta;
    if (new_count <= 0) {
        if (found) {
            const EventTypeCountEntry* removed = EventTypeCountMap::erase(_type_counts, lookup);
            if (removed && removed->type) mem_free((void*)removed->type);
        }
        return;
    }

    // Listener compaction frees listener.type. The dispatch index must own its
    // key so removing one listener cannot hide peers of the same event type.
    const char* owned_type = found ? found->type : mem_strdup(type, MEM_CAT_JS_RUNTIME);
    if (!owned_type) return;
    EventTypeCountEntry updated = {owned_type, new_count};
    EventTypeCountMap::set(_type_counts, updated);
    if (EventTypeCountMap::oom(_type_counts)) {
        if (!found) mem_free((void*)owned_type);
        EventTypeCountMap::destroy(_type_counts);
        _type_counts = nullptr;
        log_error("js-dom-events: listener type index allocation failed");
    }
}

bool dom_event_type_has_js_listeners(const char* type) {
    // Lambda-only documents need not have initialized the JS listener registry.
    if (!dom_event_rt_state || !_type_counts || !type) return false;
    EventTypeCountEntry lookup = {type, 0};
    const EventTypeCountEntry* found = EventTypeCountMap::get(_type_counts, lookup);
    return found && found->count > 0;
}

static void tombstone_listener(EventListener* listener) {
    if (!listener || listener->removed) return;
    listener->removed = true;
    note_listener_type(listener->type, -1);
    event_gc_owner_changed(listener->gc_owner);
}

static void nl_push(NodeListeners* nl, EventListener listener) {
    if (nl->count >= nl->capacity) {
        int new_cap = nl->capacity == 0 ? 8 : nl->capacity * 2;
        EventListener* new_items = (EventListener*)mem_calloc(new_cap, sizeof(EventListener), MEM_CAT_JS_RUNTIME);
        if (nl->items && nl->count > 0) {
            memcpy(new_items, nl->items, nl->count * sizeof(EventListener));
            mem_free(nl->items);
        }
        nl->items = new_items;
        nl->capacity = new_cap;
    }
    nl->items[nl->count++] = listener;
}

static EventListener* nl_find_snapshot_listener(NodeListeners* nl, uint64_t order) {
    if (!nl) return nullptr;
    for (int i = 0; i < nl->count; i++) {
        EventListener* el = &nl->items[i];
        if (el->removed) continue;
        if (el->order == order) {
            return el;
        }
    }
    return nullptr;
}

static EventListener* nl_find_idl_listener(NodeListeners* nl, const char* type) {
    if (!nl || !type) return nullptr;
    for (int i = 0; i < nl->count; i++) {
        EventListener* listener = &nl->items[i];
        if (!listener->removed && listener->is_idl_handler && listener->type &&
            strcmp(listener->type, type) == 0) {
            return listener;
        }
    }
    return nullptr;
}

extern "C" Item dom_event_handler_for_node(void* dom_node, const char* event_type) {
    EventListener* handler = nl_find_idl_listener(find_listeners(dom_node), event_type);
    return handler ? Item{.item = *handler->callback_root} : ItemNull;
}

static bool event_handler_target_supported(Item target) {
    Item global = dom_realm_global();
    if (target.item != 0 && target.item == global.item) return true;
    if (dom_event_is_document_target(target)) return true;
    if (dom_unwrap_element(target) || event_gc_owner(target)) return true;
    if (js_performance_is_target(target)) return true;
    return get_type_id(target) == LMD_TYPE_MAP &&
           (js_class_id(target) == JS_CLASS_EVENT_TARGET || js_class_id(target) == JS_CLASS_FILE_READER);
}

static void event_handler_property_set_for_key(void* key, Item target,
                                                const char* property_name,
                                                int property_name_len,
                                                Item value,
                                                DomDocument* owner_doc,
                                                DomNodeRef node_ref) {
    if (!property_name || property_name_len < 3 || property_name[0] != 'o' ||
        property_name[1] != 'n' || !key) {
        return;
    }

    char stack_type[64];
    int type_len = property_name_len - 2;
    if (type_len <= 0 || type_len >= (int)sizeof(stack_type)) return;
    str_copy(stack_type, sizeof(stack_type), property_name + 2, (size_t)type_len);

    if (owner_doc && node_ref.address && !dom_node_ref_validate(owner_doc, node_ref)) return;
    NodeListeners* listeners = find_listeners(key);
    if (!listeners) {
        listeners = get_or_create_listeners(key, owner_doc, node_ref, target);
    }
    if (!listeners) return;

    EventListener* handler = nl_find_idl_listener(listeners, stack_type);
    if (!dom_realm_is_callable(value)) {
        if (handler) tombstone_listener(handler);
        return;
    }
    if (handler) {
        *handler->callback_root = value.item;
        return;
    }

    char* type_copy = mem_strdup(stack_type, MEM_CAT_JS_RUNTIME);
    void* gc_owner = event_gc_owner(target);
    uint64_t* callback_root = event_listener_slot(value, gc_owner);
    if (!type_copy || !callback_root) {
        if (type_copy) mem_free(type_copy);
        if (callback_root) {
            heap_unregister_gc_root(callback_root);
            mem_free(callback_root);
        }
        log_error("js-dom-events: failed to root '%s' handler", stack_type);
        return;
    }
    EventListener listener = {};
    listener.type = type_copy;
    listener.callback_root = callback_root;
    listener.gc_owner = gc_owner;
    listener.order = ++_event_registration_order;
    listener.is_idl_handler = true;
    nl_push(listeners, listener);
    note_listener_type(listener.type, 1);
    event_gc_owner_changed(listener.gc_owner);
}

extern "C" void dom_event_handler_property_set(Item target,
                                                    const char* property_name,
                                                    int property_name_len,
                                                    Item value) {
    if (!dom_event_runtime_state_ensure() || !event_handler_target_supported(target)) return;
    void* key = get_event_target_key(target);
    DomNode* node = (DomNode*)dom_unwrap_element(target);
    DomDocument* owner_doc = node && node->is_element()
        ? node->as_element()->doc : nullptr;
    DomNodeRef node_ref = node ? dom_node_ref(node) : DomNodeRef{nullptr, 0};
    event_handler_property_set_for_key(key, target, property_name,
                                       property_name_len, value, owner_doc, node_ref);
}

extern "C" void dom_event_handler_property_set_for_node(
        void* dom_node, const char* property_name, int property_name_len, Item value) {
    if (!dom_event_runtime_state_ensure()) return;
    DomNode* node = (DomNode*)dom_node;
    DomDocument* owner_doc = node && node->is_element()
        ? node->as_element()->doc : nullptr;
    DomNodeRef node_ref = node ? dom_node_ref(node) : DomNodeRef{nullptr, 0};
    event_handler_property_set_for_key(dom_node, ItemNull, property_name,
                                       property_name_len, value, owner_doc, node_ref);
}

// ============================================================================
// Parse options argument
// ============================================================================

static Item parse_listener_options(Item opts, bool* capture, bool* once,
                                    bool* passive, bool* has_passive,
                                    Item* signal_out) {
    *capture = false;
    *once = false;
    *passive = false;
    *has_passive = false;
    *signal_out = ItemNull;

    if (opts.item == 0 || get_type_id(opts) == LMD_TYPE_NULL ||
        get_type_id(opts) == LMD_TYPE_UNDEFINED) {
        return ItemNull;
    }

    // boolean argument = useCapture. Per WebIDL, anything that is not a
    // dictionary (object/map) is converted via ToBoolean for the boolean union.
    TypeId tid = get_type_id(opts);
    if (tid != LMD_TYPE_MAP) {
        *capture = js_is_truthy(opts);
        return ItemNull;
    }

    // options object: {capture, once, passive, signal}
    if (tid == LMD_TYPE_MAP) {
        Item cap_key = js_name_item("capture");
        Item once_key = js_name_item("once");
        Item passive_key = js_name_item("passive");
        Item signal_key = js_name_item("signal");

        Item cap_val = dom_realm_get(opts, cap_key);
        Item once_val = dom_realm_get(opts, once_key);
        Item passive_val = dom_realm_get(opts, passive_key);
        Item signal_val = dom_realm_get(opts, signal_key);

        if (cap_val.item != 0 && get_type_id(cap_val) != LMD_TYPE_UNDEFINED)
            *capture = js_is_truthy(cap_val);
        if (once_val.item != 0 && get_type_id(once_val) != LMD_TYPE_UNDEFINED)
            *once = js_is_truthy(once_val);
        if (passive_val.item != 0 && get_type_id(passive_val) != LMD_TYPE_UNDEFINED) {
            *passive = js_is_truthy(passive_val);
            *has_passive = true;
        }
        if (signal_val.item != 0) {
            TypeId st = get_type_id(signal_val);
            if (st == LMD_TYPE_NULL) {
                // Per spec, signal must be an AbortSignal — null is a TypeError.
                Item n = js_name_item("TypeError");
                Item m = js_name_item(
                    "Failed to execute 'addEventListener' on 'EventTarget': "
                    "member signal is not of type 'AbortSignal'.");
                return dom_raise(n, m);
            }
            if (st == LMD_TYPE_MAP) {
                *signal_out = signal_val;
            }
        }
    }
    return ItemNull;
}

// returns true if signal_item is an already-aborted AbortSignal
static bool signal_is_aborted(Item signal_item) {
    if (signal_item.item == 0) return false;
    TypeId t = get_type_id(signal_item);
    if (t != LMD_TYPE_MAP) return false;
    Item ab = dom_realm_get_cstr(signal_item, "aborted");
    return js_is_truthy(ab);
}

static bool has_active_nonpassive_input_listener(void* key, const char* type) {
    NodeListeners* listeners = find_listeners(key);
    if (!listeners) return false;
    RootFrame roots(1);
    Rooted<Item> signal_root(roots, ItemNull);
    for (int i = 0; i < listeners->count; i++) {
        EventListener* listener = &listeners->items[i];
        if (listener->removed || listener->passive || !listener->type ||
            strcmp(listener->type, type) != 0) continue;
        signal_root.set(event_listener_root_item(listener->signal_root));
        if (!signal_is_aborted(signal_root.get())) return true;
    }
    return false;
}

extern "C" bool dom_input_event_cancelable(void* target_node, const char* type) {
    if (!dom_event_runtime_state_ensure()) return false;
    // Input dispatch follows the same element → document → window path as
    // EventTarget; passive-only paths cannot cancel the native scroll.
    for (DomNode* node = (DomNode*)target_node; node; node = node->parent) {
        if (has_active_nonpassive_input_listener(node, type)) return true;
    }
    return has_active_nonpassive_input_listener((void*)&_document_sentinel, type) ||
           has_active_nonpassive_input_listener((void*)&_window_sentinel, type);
}

// ============================================================================
// addEventListener / removeEventListener
// ============================================================================

Item dom_add_event_listener(Item elem_item, Item type_item, Item cb_item, Item opts_item) {
    if (!dom_event_runtime_state_ensure()) return ItemNull;
    const char* type = fn_to_cstr(type_item);
    if (!type) {
        log_debug("dom_add_event_listener: invalid type");
        return ItemNull;
    }

    // Per spec the options flattening happens before any further checks; in
    // particular it must run even when the callback is null so getter side
    // effects (used by feature-detection code) fire.
    bool capture = false, once = false, passive = false, has_passive = false;
    Item signal = ItemNull;
    Item options_result = parse_listener_options(opts_item, &capture, &once, &passive,
        &has_passive, &signal);
    if (item_is_error(options_result)) return options_result;

    // Per spec: addEventListener with null/undefined callback is a no-op.
    TypeId cb_tid = get_type_id(cb_item);
    if (cb_item.item == 0 || cb_tid == LMD_TYPE_NULL || cb_tid == LMD_TYPE_UNDEFINED) {
        return ItemNull;
    }
    // Callback must be either a function or an object with handleEvent (checked
    // lazily at dispatch time). Reject obviously-bad types like numbers/booleans.
    if (cb_tid != LMD_TYPE_FUNC && cb_tid != LMD_TYPE_MAP && cb_tid != LMD_TYPE_ELEMENT) {
        log_debug("dom_add_event_listener: callback must be function or object (got tid=%d)", cb_tid);
        return ItemNull;
    }

    // Per spec: if signal is an already-aborted AbortSignal, do not add.
    if (signal_is_aborted(signal)) {
        return ItemNull;
    }

    void* key = get_event_target_key(elem_item);

    // HTML "default passive" rule: when `passive` is omitted in the options,
    // listeners for touchstart/touchmove/wheel/mousewheel on window /
    // document / documentElement / body default to passive=true.
    // https://dom.spec.whatwg.org/#default-passive-value
    if (!has_passive) {
        bool is_passive_event = (strcmp(type, "touchstart") == 0 ||
                                 strcmp(type, "touchmove") == 0 ||
                                 strcmp(type, "wheel") == 0 ||
                                 strcmp(type, "mousewheel") == 0);
        if (is_passive_event) {
            bool is_root_target = false;
            if (key == (void*)&_window_sentinel ||
                key == (void*)&_document_sentinel) {
                is_root_target = true;
            } else {
                DomElement* el = (DomElement*)dom_unwrap_element(elem_item);
                if (el && el->tag_name() &&
                    (str_icmp_cstr(el->tag_name(), "html") == 0 ||
                     str_icmp_cstr(el->tag_name(), "body") == 0)) {
                    is_root_target = true;
                }
            }
            if (is_root_target) {
                passive = true;
                has_passive = true;
            }
        }
    }

    DomNode* event_node = (DomNode*)dom_unwrap_element(elem_item);
    DomDocument* event_doc = nullptr;
    if (event_node) {
        for (DomNode* current = event_node; current; current = current->parent) {
            if (current->is_element() && current->as_element()->doc) {
                event_doc = current->as_element()->doc;
                break;
            }
        }
        if (!event_doc) event_doc = (DomDocument*)dom_get_document();
    }
    DomNodeRef event_ref = event_node ? dom_node_ref(event_node) : DomNodeRef{nullptr, 0};
    if (event_node && (!event_doc || !dom_node_ref_validate(event_doc, event_ref))) return ItemNull;
    NodeListeners* nl = get_or_create_listeners(
        key, event_doc, event_ref, elem_item);
    if (!nl) {
        log_error("js-dom-events: failed to retain listener target");
        return ItemNull;
    }

    // check for duplicate (same type + callback + capture); ignore tombstones
    for (int i = 0; i < nl->count; i++) {
        EventListener* el = &nl->items[i];
        if (el->removed) continue;
        if (!el->is_idl_handler && strcmp(el->type, type) == 0 && el->capture == capture &&
            event_listener_root_item(el->callback_root).item == cb_item.item) {
            log_debug("dom_add_event_listener: duplicate listener for '%s', skipping", type);
            return ItemNull;
        }
    }

    // allocate type string copy
    size_t type_len = strlen(type);
    char* type_copy = (char*)mem_calloc(1, type_len + 1, MEM_CAT_JS_RUNTIME);
    memcpy(type_copy, type, type_len);

    EventListener listener = {};
    listener.type = type_copy;
    // Listener storage lives outside the traced heap and can outlive the
    // registration turn. Stable root slots keep callbacks alive and receive
    // forwarding-pointer updates when a later event triggers collection.
    listener.gc_owner = event_gc_owner(elem_item);
    listener.callback_root = event_listener_slot(cb_item, listener.gc_owner);
    listener.signal_root = signal.item != 0 && get_type_id(signal) != LMD_TYPE_NULL
        ? event_listener_slot(signal, listener.gc_owner) : nullptr;
    if (!listener.callback_root ||
        (signal.item != 0 && get_type_id(signal) != LMD_TYPE_NULL && !listener.signal_root)) {
        event_listener_release_roots(&listener);
        mem_free(type_copy);
        log_error("dom_add_event_listener: failed to root '%s' listener", type);
        return ItemNull;
    }
    listener.order = ++_event_registration_order;
    listener.capture = capture;
    listener.once = once;
    listener.passive = passive;

    nl_push(nl, listener);
    note_listener_type(listener.type, 1);
    event_gc_owner_changed(listener.gc_owner);
    log_debug("dom_add_event_listener: added '%s' listener (capture=%d, once=%d, passive=%d) on %p",
              type, (int)capture, (int)once, (int)passive, key);
    return ItemNull;
}

void dom_remove_event_listener(Item elem_item, Item type_item, Item cb_item, Item opts_item) {
    if (!dom_event_runtime_state_get()) return;
    const char* type = fn_to_cstr(type_item);
    if (!type) return;

    // removeEventListener only reads capture from options (per spec). Do NOT
    // read passive/signal getters here — feature-detection tests rely on this.
    bool capture = false;
    if (opts_item.item != 0) {
        TypeId opt_tid = get_type_id(opts_item);
        if (opt_tid == LMD_TYPE_MAP) {
            Item cap_val = dom_realm_get_name(opts_item, "capture");
            if (cap_val.item != 0 && get_type_id(cap_val) != LMD_TYPE_UNDEFINED)
                capture = js_is_truthy(cap_val);
        } else {
            // Non-dictionary: ToBoolean.
            capture = js_is_truthy(opts_item);
        }
    }

    void* key = get_event_target_key(elem_item);
    NodeListeners* nl = find_listeners(key);
    if (!nl) return;

    for (int i = 0; i < nl->count; i++) {
        EventListener* el = &nl->items[i];
        if (el->removed) continue;
        if (!el->is_idl_handler && strcmp(el->type, type) == 0 && el->capture == capture &&
            event_listener_root_item(el->callback_root).item == cb_item.item) {
            // tombstone — actual storage is reclaimed at next opportunity.
            // This protects in-flight dispatch loops walking the array.
            tombstone_listener(el);
            log_debug("dom_remove_event_listener: removed '%s' listener from %p", type, key);
            return;
        }
    }
}

// Compact tombstoned listeners from a NodeListeners array. Safe to call only
// when no dispatch is walking this list.
static void nl_compact(NodeListeners* nl) {
    int w = 0;
    for (int r = 0; r < nl->count; r++) {
        if (nl->items[r].removed) {
            if (nl->items[r].type) mem_free(nl->items[r].type);
            event_listener_release_roots(&nl->items[r]);
            continue;
        }
        if (w != r) nl->items[w] = nl->items[r];
        w++;
    }
    nl->count = w;
}

// ============================================================================
// Event Object Creation
// ============================================================================

// all event field writers share one key materialization path; only the value
// representation varies, so keeping conversion outside this helper avoids
// five copies of the same property write and its allocation ordering.
static void event_set_value(Item event, const char* key, Item value) {
    // D6.3.3: interning the property name can collect either argument.
    RootFrame roots(3);
    Rooted<Item> event_root(roots,event), value_root(roots,value);
    Rooted<Item> key_root(roots,js_name_item(key));
    // A live event's fields belong to its record, so write them through the
    // module's member protocol directly. Going through OrdinarySet made every
    // field write realm-dependent -- js_set_key_default reaches for the realm's
    // map_put before it consults the host -- which is why a Lambda script with
    // no realm could not dispatch at all (ESO110).
    if (dom_event_host_is(event_root.get())) {
        Item out = ItemNull;
        if (dom_event_host_named_set(event_root.get(),key_root.get(),value_root.get(),&out)) return;
    }
    dom_realm_set_name(event_root.get(),key,value_root.get());
}

#define EVENT_SET_VALUE(name, type, expression) \
    static void name(Item event, const char* key, type value) { \
        RootFrame roots(1); \
        Rooted<Item> event_root(roots,event); \
        event_set_value(event_root.get(), key, expression); \
    }
EVENT_SET_VALUE(event_set_str, const char*, value ? js_name_item(value) : ItemNull)
EVENT_SET_VALUE(event_set_bool, bool, (Item){.item = b2it(value ? 1 : 0)})
EVENT_SET_VALUE(event_set_int, int, (Item){.item = i2it(value)})
EVENT_SET_VALUE(event_set_double, double, js_make_number(value))
EVENT_SET_VALUE(event_set_item, Item, value)

#undef EVENT_SET_VALUE

static void event_mark_non_writable(Item event, const char* key) {
    Item k = js_name_item(key);
    js_mark_non_writable(event, k);
}

// Get the current event flag values from per-event slots stored on the event
// object itself (so nested dispatches don't trample each other).
static Item event_get_item(Item event, const char* key) {
    if (dom_event_host_is(event)) {
        Item v = ItemNull;
        if (dom_event_host_named_get(event, js_name_item(key), &v)) return v;
        return ItemNull;
    }
    return dom_realm_get_name(event, key);
}

static bool event_flag_get(Item event, const char* key) {
    if (dom_event_host_is(event)) {
        Item v = ItemNull;
        if (dom_event_host_named_get(event, js_name_item(key), &v)) return js_is_truthy(v);
        return false;
    }
    return js_is_truthy(dom_realm_get(event, js_name_item(key)));
}

static bool js_event_is_object(Item event) {
    return dom_event_host_is(event);
}

// Per-event state and standard methods live on the native record, including
// the Jube-declared preventDefault/stopPropagation/composedPath entry points.

// initEvent(type, bubbles, cancelable) — legacy. No-op while dispatching.
extern "C" Item js_event_init_event(Item type_arg, Item b_arg, Item c_arg) {
    // Per spec, type is mandatory — throw TypeError if missing/undefined.
    TypeId tt = get_type_id(type_arg);
    if (type_arg.item == 0 || tt == LMD_TYPE_UNDEFINED) {
        Item n = js_name_item("TypeError");
        Item m = js_name_item(
            "Failed to execute 'initEvent' on 'Event': "
            "1 argument required, but only 0 present.");
        return dom_raise(n, m);
    }
    Item ev = dom_realm_receiver();
    if (!js_event_is_object(ev)) return make_js_undefined();
    Item args[] = {type_arg, b_arg, c_arg};
    Item result = ItemNull;
    dom_event_host_call(ev, "initEvent", args, 3, &result);
    return make_js_undefined();
}

extern "C" Item js_event_init_time_event(Item type_arg, Item view_arg, Item detail_arg) {
    RootFrame roots(4);
    Rooted<Item> event(roots, dom_realm_receiver());
    Rooted<Item> type(roots, type_arg);
    Rooted<Item> view(roots, view_arg);
    Rooted<Item> detail_root(roots, detail_arg);
    if (!js_event_is_object(event.get()) || event_flag_get(event.get(), "__dispatch_flag"))
        return make_js_undefined();
    // argument conversion can run JS or throw; finish it before mutating the event.
    JS_ASSIGN_OR_RETURN(numeric, js_to_number(detail_root.get()));
    double detail = 0;
    item_try_to_double(numeric, &detail);
    // TimeEvent.detail is an IDL long, including modulo conversion outside its signed range.
    detail = isfinite(detail) ? fmod(trunc(detail), 4294967296.0) : 0;
    if (detail < 0) detail += 4294967296.0;
    if (detail >= 2147483648.0) detail -= 4294967296.0;
    Item initialized = js_event_init_event(type.get(), Item{.item = ITEM_FALSE}, Item{.item = ITEM_FALSE});
    if (item_is_error(initialized)) return initialized;
    if (!view.get().item || get_type_id(view.get()) == LMD_TYPE_UNDEFINED) view.set(ItemNull);
    dom_event_host_set_time_values(event.get(), view.get(), js_make_number(detail));
    return make_js_undefined();
}

// initCustomEvent(type, bubbles, cancelable, detail) — legacy.
extern "C" Item js_event_init_custom_event(Item type_arg, Item b_arg, Item c_arg, Item detail_arg) {
    Item init_result = js_event_init_event(type_arg, b_arg, c_arg);
    if (item_is_error(init_result)) return init_result;
    Item ev = dom_realm_receiver();
    if (js_event_is_object(ev)) {
        // Per spec, omitted detail defaults to null (not undefined).
        TypeId dt = get_type_id(detail_arg);
        if (detail_arg.item == 0 || dt == LMD_TYPE_UNDEFINED) detail_arg = ItemNull;
        event_set_item(ev, "detail", detail_arg);
    }
    return make_js_undefined();
}

// initTextEvent(type, bubbles, cancelable, view, data, inputMethod, locale)
// Legacy WebKit/Blink editing tests still use this obsolete API.
extern "C" Item js_event_init_text_event(Item type_arg, Item b_arg,
        Item c_arg, Item view_arg, Item data_arg, Item input_method_arg,
        Item locale_arg) {
    Item init_result = js_event_init_event(type_arg, b_arg, c_arg);
    if (item_is_error(init_result)) return init_result;
    Item ev = dom_realm_receiver();
    if (!js_event_is_object(ev)) return make_js_undefined();
    if (event_flag_get(ev, "__dispatch_flag")) return make_js_undefined();

    TypeId vt = get_type_id(view_arg);
    if (view_arg.item == 0 || vt == LMD_TYPE_UNDEFINED)
        event_set_item(ev, "view", ItemNull);
    else
        event_set_item(ev, "view", view_arg);

    const char* data = fn_to_cstr(data_arg);
    event_set_str(ev, "data", data ? data : "");

    TypeId mt = get_type_id(input_method_arg);
    if (input_method_arg.item == 0 || mt == LMD_TYPE_UNDEFINED)
        event_set_int(ev, "inputMethod", 0);
    else {
        Item num = js_to_number(input_method_arg);
        TypeId nt = get_type_id(num);
        if (nt == LMD_TYPE_INT) event_set_int(ev, "inputMethod", (int)it2i(num));
        else if (nt == LMD_TYPE_INT64) event_set_int(ev, "inputMethod", (int)it2l(num));
        else if (nt == LMD_TYPE_FLOAT) event_set_int(ev, "inputMethod", (int)it2d(num));
        else event_set_int(ev, "inputMethod", 0);
    }

    const char* locale = fn_to_cstr(locale_arg);
    event_set_str(ev, "locale", locale ? locale : "");
    return make_js_undefined();
}

static Item js_create_event_init_with_class(const char* type, bool bubbles,
        bool cancelable, bool composed, JsClass class_id, bool use_current_new_target = true) {
    RootFrame roots(3);
    Rooted<Item> event_root(roots, dom_event_host_create(type, bubbles,
        cancelable, composed, (int)class_id));
    Rooted<Item> init_key_root(roots, ItemNull);
    Rooted<Item> init_function_root(roots, ItemNull);
    // Event construction performs many allocating property writes; keep the
    // partially initialized receiver precise until it is returned to JS.
    Item event = event_root.get();

    // The host carrier has no realm until JS constructs it. Capture the
    // intrinsic class prototype now, so Lambda-only dispatch never causes the
    // bridge to lazily construct JS intrinsics without a JS Input.
    dom_event_host_set_prototype_override(event,
        dom_realm_intrinsic_prototype((int)class_id));

    event_set_int(event, "eventPhase", 0);  // NONE initially
    event_set_double(event, "timeStamp", event_now_ms());

    // target / currentTarget / srcElement default to null.
    event_set_item(event, "target", ItemNull);
    event_set_item(event, "srcElement", ItemNull);
    event_set_item(event, "currentTarget", ItemNull);

    // D6.3.3: function allocation can collect an unrooted property-name Item.
    init_key_root.set(make_string_item("initEvent"));
    init_function_root.set(dom_realm_new_function(js_event_init_event));
    dom_realm_set(event_root.get(), init_key_root.get(), init_function_root.get());

    // F17 projects legacy aliases directly from the native record. Per-wrapper
    // accessors would recreate a second cancellation state.

    if (use_current_new_target) event_apply_new_target_prototype(event);

    return event_root.get();
}

JS_FORWARD_ITEM(js_create_event_init,
    (const char* type, bool bubbles, bool cancelable, bool composed),
    js_create_event_init_with_class,
    (type, bubbles, cancelable, composed, JS_CLASS_EVENT))
JS_FORWARD_ITEM(js_create_event, (const char* type, bool bubbles, bool cancelable),
    js_create_event_init, (type, bubbles, cancelable, false))

Item js_create_time_event_init(const char* type, double detail, Item view) {
    RootFrame roots(4);
    Rooted<Item> view_root(roots, view);
    Rooted<Item> event(roots, js_create_event(type, false, false));
    Rooted<Item> key(roots, js_name_item("initTimeEvent"));
    Rooted<Item> method(roots, dom_realm_new_function(js_event_init_time_event));
    dom_realm_set(event.get(), key.get(), method.get());
    dom_event_host_set_time_values(event.get(), view_root.get(), js_make_number(detail));
    return event.get();
}

Item js_create_text_event_init(const char* type, bool bubbles, bool cancelable,
                               bool composed, Item view, const char* data) {
    RootFrame roots(2);
    Rooted<Item> view_root(roots, view);
    Rooted<Item> event_root(roots, js_create_event_init_with_class(type, bubbles,
        cancelable, composed, JS_CLASS_EVENT));
    event_set_item(event_root.get(), "view", view_root.get().item ? view_root.get() : ItemNull);
    event_set_str(event_root.get(), "data", data ? data : "");
    event_set_int(event_root.get(), "inputMethod", 0);
    event_set_str(event_root.get(), "locale", "");
    Item ite_key = js_name_item("initTextEvent");
    dom_realm_set(event_root.get(), ite_key,
        dom_realm_new_function(js_event_init_text_event));
    return event_root.get();
}

Item js_create_custom_event_init(const char* type, bool bubbles, bool cancelable,
                                 bool composed, Item detail) {
    RootFrame roots(2);
    Rooted<Item> detail_root(roots, detail);
    Rooted<Item> event_root(roots, js_create_event_init_with_class(type, bubbles,
        cancelable, composed, JS_CLASS_CUSTOM_EVENT));
    event_set_item(event_root.get(), "detail", detail_root.get());
    Item ice_key = js_name_item("initCustomEvent");
    dom_realm_set(event_root.get(), ice_key,
        dom_realm_new_function(js_event_init_custom_event));
    return event_root.get();
}

// ============================================================================
// Generic EventTarget — plain JS object with addEventListener / removeEventListener
// / dispatchEvent methods bound such that `this` is the storage key.
// ============================================================================

extern "C" Item js_eventtarget_add_listener(Item type, Item callback, Item opts) {
    Item self = dom_realm_receiver();
    Item result = dom_add_event_listener(self, type, callback, opts);
    if (item_is_error(result)) return result;
    return make_js_undefined();
}

extern "C" Item js_eventtarget_remove_listener(Item type, Item callback, Item opts) {
    Item self = dom_realm_receiver();
    dom_remove_event_listener(self, type, callback, opts);
    return make_js_undefined();
}

extern "C" Item js_eventtarget_dispatch(Item event_item) {
    Item self = dom_realm_receiver();
    return dom_dispatch_event(self, event_item);
}

void js_event_target_install_methods(Item target) {
    // method allocation can collect the new target and earlier method keys.
    RootFrame roots(3);
    Rooted<Item> target_root(roots, target);
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> function_root(roots, ItemNull);
#define JS_EVENT_TARGET_METHODS(M) \
    M("addEventListener", js_eventtarget_add_listener) \
    M("removeEventListener", js_eventtarget_remove_listener) M("dispatchEvent", js_eventtarget_dispatch)
#define JS_EVENT_TARGET_INSTALL_METHOD(name, target) \
    key_root.set(make_string_item(name)); \
    function_root.set(dom_realm_new_function(target)); \
    dom_realm_set(target_root.get(), key_root.get(), function_root.get());
    JS_EVENT_TARGET_METHODS(JS_EVENT_TARGET_INSTALL_METHOD)
#undef JS_EVENT_TARGET_INSTALL_METHOD
#undef JS_EVENT_TARGET_METHODS
}

Item js_create_event_target(void) {
    RootFrame roots(1);
    Rooted<Item> target(roots, dom_realm_new_object_of_class(JS_CLASS_EVENT_TARGET));
    // host-created targets need the same prototype as constructed EventTargets.
    dom_realm_set_prototype(target.get(), dom_realm_intrinsic_prototype(JS_CLASS_EVENT_TARGET));
    return target.get();
}

// ============================================================================
// Event subclasses (UIEvent / MouseEvent / KeyboardEvent / FocusEvent /
// WheelEvent / CompositionEvent). Each is a thin wrapper that builds the
// base Event object then stamps in the dictionary fields with the spec
// defaults.
// ============================================================================

static Item read_init(Item init, const char* key) {
    if (init.item == 0) return ItemNull;
    if (!js_is_object_value(init)) return ItemNull;
    return dom_realm_get_name(init, key);
}

static bool init_present(Item v) {
    if (v.item == 0) return false;
    TypeId t = get_type_id(v);
    return t != LMD_TYPE_NULL && t != LMD_TYPE_UNDEFINED;
}

static bool init_bool(Item init, const char* key, bool def) {
    Item v = read_init(init, key);
    if (!init_present(v)) return def;
    return js_is_truthy(v);
}

static int init_int(Item init, const char* key, int def) {
    Item v = read_init(init, key);
    if (!init_present(v)) return def;
    Item num = js_to_number(v);
    TypeId t = get_type_id(num);
    if (t == LMD_TYPE_INT) return (int)it2i(num);
    if (t == LMD_TYPE_INT64) return (int)it2l(num);
    if (t == LMD_TYPE_FLOAT) return (int)it2d(num);
    return def;
}

static double init_double(Item init, const char* key, double def) {
    Item v = read_init(init, key);
    if (!init_present(v)) return def;
    Item num = js_to_number(v);
    TypeId t = get_type_id(num);
    if (t == LMD_TYPE_FLOAT) return it2d(num);
    if (t == LMD_TYPE_INT) return (double)it2i(num);
    if (t == LMD_TYPE_INT64) return (double)it2l(num);
    return def;
}

static const char* init_str(Item init, const char* key, const char* def) {
    Item v = read_init(init, key);
    if (!init_present(v)) return def;
    const char* s = fn_to_cstr(v);
    return s ? s : def;
}

static Item init_nullable_str_item(Item init, const char* key) {
    Item v = read_init(init, key);
    if (v.item == 0) return ItemNull;
    TypeId t = get_type_id(v);
    if (t == LMD_TYPE_NULL || t == LMD_TYPE_UNDEFINED) return ItemNull;
    const char* s = fn_to_cstr(v);
    return s ? js_name_item(s) : ItemNull;
}

static Item init_item(Item init, const char* key) {
    Item v = read_init(init, key);
    if (!init_present(v)) return ItemNull;
    return v;
}

// EventModifierInit dict members shared by Mouse/Keyboard.
static void stamp_modifiers(Item ev, Item init) {
    event_set_bool(ev, "ctrlKey",  init_bool(init, "ctrlKey", false));
    event_set_bool(ev, "shiftKey", init_bool(init, "shiftKey", false));
    event_set_bool(ev, "altKey",   init_bool(init, "altKey", false));
    event_set_bool(ev, "metaKey",  init_bool(init, "metaKey", false));
    event_set_bool(ev, "modifierAltGraph", init_bool(init, "modifierAltGraph", false));
    event_set_bool(ev, "modifierCapsLock", init_bool(init, "modifierCapsLock", false));
    event_set_bool(ev, "modifierFn", init_bool(init, "modifierFn", false));
    event_set_bool(ev, "modifierFnLock", init_bool(init, "modifierFnLock", false));
    event_set_bool(ev, "modifierHyper", init_bool(init, "modifierHyper", false));
    event_set_bool(ev, "modifierNumLock", init_bool(init, "modifierNumLock", false));
    event_set_bool(ev, "modifierScrollLock", init_bool(init, "modifierScrollLock", false));
    event_set_bool(ev, "modifierSuper", init_bool(init, "modifierSuper", false));
    event_set_bool(ev, "modifierSymbol", init_bool(init, "modifierSymbol", false));
    event_set_bool(ev, "modifierSymbolLock", init_bool(init, "modifierSymbolLock", false));
}

extern "C" Item js_event_get_modifier_state(Item key_arg) {
    Item ev = dom_realm_receiver();
    if (!js_event_is_object(ev)) return (Item){.item = ITEM_FALSE};
    const char* key = fn_to_cstr(key_arg);
    if (!key) return (Item){.item = ITEM_FALSE};
    char buf[64]; buf[0] = 0;
    if (strcmp(key, "Alt") == 0) snprintf(buf, sizeof(buf), "altKey");
    else if (strcmp(key, "Control") == 0) snprintf(buf, sizeof(buf), "ctrlKey");
    else if (strcmp(key, "Shift") == 0)   snprintf(buf, sizeof(buf), "shiftKey");
    else if (strcmp(key, "Meta") == 0)    snprintf(buf, sizeof(buf), "metaKey");
    else snprintf(buf, sizeof(buf), "modifier%s", key);
    Item v = dom_realm_get_name(ev, buf);
    return (Item){.item = (js_is_truthy(v)) ? ITEM_TRUE : ITEM_FALSE};
}

// Build a UIEvent base. `view` is constrained to be Window, null, or undefined
// (per IDL); throws TypeError if a non-Window/non-null value is supplied.
static Item build_ui_event(const char* type, Item init, const char* class_name) {
    RootFrame roots(2);
    Rooted<Item> init_root(roots, init);
    JsClass class_id = js_class_from_name(class_name,
        class_name ? (int)strlen(class_name) : 0);
    Rooted<Item> event_root(roots, js_create_event_init_with_class(type ? type : "",
        init_bool(init_root.get(), "bubbles", false),
        init_bool(init_root.get(), "cancelable", false),
        init_bool(init_root.get(), "composed", false), class_id));
    Item view = init_item(init_root.get(), "view");
    // Per IDL view is Window? — we accept null/undefined or a value that looks
    // like the global window object. Reject other types with TypeError.
    if (init_present(view)) {
        TypeId vt = get_type_id(view);
        if (vt != LMD_TYPE_MAP && vt != LMD_TYPE_VMAP) {
            Item n = js_name_item("TypeError");
            Item m = js_name_item(
                "Failed to construct event: view member is not of type Window.");
            return dom_raise(n, m);
        }
        event_set_item(event_root.get(), "view", view);
    } else {
        event_set_item(event_root.get(), "view", ItemNull);
    }
    event_set_int(event_root.get(), "detail", init_int(init_root.get(), "detail", 0));
    return event_root.get();
}

#define JS_DOM_UI_EVENT_CTOR(name, class_name) \
    extern "C" Item name(Item type_arg, Item init_arg) { \
        return build_ui_event(fn_to_cstr(type_arg), init_arg, class_name); \
    }
JS_DOM_UI_EVENT_CTOR(js_ctor_ui_event_fn, "UIEvent")

extern "C" Item js_ctor_focus_event_fn(Item type_arg, Item init_arg) {
    RootFrame roots(3);
    Rooted<Item> type_root(roots, type_arg);
    Rooted<Item> init_root(roots, init_arg);
    JS_ASSIGN_OR_RETURN(ev, build_ui_event(fn_to_cstr(type_root.get()), init_root.get(), "FocusEvent"));
    Rooted<Item> event_root(roots, ev);
    event_set_item(event_root.get(), "relatedTarget", init_item(init_root.get(), "relatedTarget"));
    return event_root.get();
}

static Item js_ctor_mouse_event_with_class(Item type_arg, Item init_arg,
        const char* class_name) {
    // D6.3.3: each event property write may collect the init and event carriers.
    RootFrame roots(3);
    Rooted<Item> type_root(roots, type_arg);
    Rooted<Item> init_root(roots, init_arg);
    JS_ASSIGN_OR_RETURN(ev, build_ui_event(fn_to_cstr(type_root.get()), init_root.get(), class_name));
    Rooted<Item> event_root(roots, ev);
    stamp_modifiers(event_root.get(), init_root.get());
    event_set_double(event_root.get(), "screenX", init_double(init_root.get(), "screenX", 0.0));
    event_set_double(event_root.get(), "screenY", init_double(init_root.get(), "screenY", 0.0));
    event_set_double(event_root.get(), "clientX", init_double(init_root.get(), "clientX", 0.0));
    event_set_double(event_root.get(), "clientY", init_double(init_root.get(), "clientY", 0.0));
    event_set_double(event_root.get(), "pageX",   init_double(init_root.get(), "pageX", 0.0));
    event_set_double(event_root.get(), "pageY",   init_double(init_root.get(), "pageY", 0.0));
    event_set_double(event_root.get(), "x",       init_double(init_root.get(), "clientX", 0.0));
    event_set_double(event_root.get(), "y",       init_double(init_root.get(), "clientY", 0.0));
    event_set_double(event_root.get(), "offsetX", 0.0);
    event_set_double(event_root.get(), "offsetY", 0.0);
    event_set_double(event_root.get(), "movementX", init_double(init_root.get(), "movementX", 0.0));
    event_set_double(event_root.get(), "movementY", init_double(init_root.get(), "movementY", 0.0));
    event_set_int(event_root.get(), "button",  init_int(init_root.get(), "button", 0));
    event_set_int(event_root.get(), "buttons", init_int(init_root.get(), "buttons", 0));
    event_set_item(event_root.get(), "relatedTarget", init_item(init_root.get(), "relatedTarget"));
    dom_realm_set_name(event_root.get(), "getModifierState", dom_realm_new_function(js_event_get_modifier_state));
    return event_root.get();
}

#define JS_DOM_MOUSE_EVENT_CTOR(name, class_name) \
    extern "C" Item name(Item type_arg, Item init_arg) { \
        return js_ctor_mouse_event_with_class(type_arg, init_arg, class_name); \
    }
JS_DOM_MOUSE_EVENT_CTOR(js_ctor_mouse_event_fn, "MouseEvent")
#undef JS_DOM_MOUSE_EVENT_CTOR

extern "C" Item js_ctor_wheel_event_fn(Item type_arg, Item init_arg) {
    JS_ASSIGN_OR_RETURN(ev, js_ctor_mouse_event_with_class(type_arg, init_arg, "WheelEvent"));
    event_set_double(ev, "deltaX", init_double(init_arg, "deltaX", 0.0));
    event_set_double(ev, "deltaY", init_double(init_arg, "deltaY", 0.0));
    event_set_double(ev, "deltaZ", init_double(init_arg, "deltaZ", 0.0));
    event_set_int(ev, "deltaMode", init_int(init_arg, "deltaMode", 0));
    event_set_int(ev, "DOM_DELTA_PIXEL", 0);
    event_set_int(ev, "DOM_DELTA_LINE", 1);
    event_set_int(ev, "DOM_DELTA_PAGE", 2);
    return ev;
}

extern "C" Item js_ctor_keyboard_event_fn(Item type_arg, Item init_arg) {
    RootFrame roots(3);
    Rooted<Item> type_root(roots,type_arg), init_root(roots,init_arg);
    JS_ASSIGN_OR_RETURN(ev, build_ui_event(fn_to_cstr(type_root.get()),init_root.get(),"KeyboardEvent"));
    Rooted<Item> event_root(roots,ev);
    stamp_modifiers(event_root.get(), init_root.get());
    event_set_str(event_root.get(), "key",  init_str(init_root.get(), "key", ""));
    event_set_str(event_root.get(), "code", init_str(init_root.get(), "code", ""));
    event_set_int(event_root.get(), "location",     init_int(init_root.get(), "location", 0));
    event_set_bool(event_root.get(), "repeat",      init_bool(init_root.get(), "repeat", false));
    event_set_bool(event_root.get(), "isComposing", init_bool(init_root.get(), "isComposing", false));
    event_set_int(event_root.get(), "charCode",     init_int(init_root.get(), "charCode", 0));
    event_set_int(event_root.get(), "keyCode",      init_int(init_root.get(), "keyCode", 0));
    event_set_int(event_root.get(), "which",        init_int(init_root.get(), "which", 0));
    event_set_int(event_root.get(), "DOM_KEY_LOCATION_STANDARD", 0);
    event_set_int(event_root.get(), "DOM_KEY_LOCATION_LEFT", 1);
    event_set_int(event_root.get(), "DOM_KEY_LOCATION_RIGHT", 2);
    event_set_int(event_root.get(), "DOM_KEY_LOCATION_NUMPAD", 3);
    dom_realm_set_name(event_root.get(), "getModifierState", dom_realm_new_function(js_event_get_modifier_state));
    return event_root.get();
}

extern "C" Item js_ctor_composition_event_fn(Item type_arg, Item init_arg) {
    RootFrame roots(3);
    Rooted<Item> type_root(roots,type_arg), init_root(roots,init_arg);
    JS_ASSIGN_OR_RETURN(ev, build_ui_event(fn_to_cstr(type_root.get()),init_root.get(),"CompositionEvent"));
    Rooted<Item> event_root(roots,ev);
    event_set_str(event_root.get(), "data", init_str(init_root.get(), "data", ""));
    return event_root.get();
}

static Item js_create_native_event_init(bool bubbles, bool cancelable,
                                        bool composed);
static Item js_create_trusted_native_event(const char* type, Item init,
                                           Item (*ctor)(Item, Item));

extern "C" Item js_create_native_composition_event(const char* type,
    const char* data)
{
    RootFrame roots(1);
    Rooted<Item> init_root(roots, js_create_native_event_init(true, false, true));
    event_set_str(init_root.get(), "data", data ? data : "");
    return js_create_trusted_native_event(type ? type : "compositionupdate", init_root.get(),
                                          js_ctor_composition_event_fn);
}

// Radiant_Design_Editable.md §13: StaticRange
// constructor. Per Input Events Level 2 / DOM, a StaticRange is an
// immutable snapshot of {startContainer, startOffset, endContainer,
// endOffset}; `collapsed` is derived. We expose the four fields and
// `collapsed` directly on the constructed object, then mark those data
// properties non-writable so script cannot mutate the snapshot.
extern "C" Item js_ctor_static_range_fn(Item init) {
    // StaticRange has a branded immutable snapshot lane; leaving it as a plain
    // map makes InputEvent treat script-created boundaries as live DOM nodes.
    RootFrame roots(4);
    Rooted<Item> init_root(roots, init);
    Rooted<Item> obj_root(roots,
        dom_realm_new_object_of_class(JS_CLASS_STATIC_RANGE));
    Rooted<Item> start_root(roots,
        init_item(init_root.get(), "startContainer"));
    Rooted<Item> end_root(roots,
        init_item(init_root.get(), "endContainer"));
    int start_offset = init_int(init_root.get(), "startOffset", 0);
    int end_offset = init_int(init_root.get(), "endOffset", 0);
    event_set_item(obj_root.get(), "startContainer", start_root.get());
    event_set_int (obj_root.get(), "startOffset",    start_offset);
    event_set_item(obj_root.get(), "endContainer",   end_root.get());
    event_set_int (obj_root.get(), "endOffset",      end_offset);
    bool collapsed = (start_root.get().item == end_root.get().item) &&
                     (start_offset == end_offset);
    event_set_bool(obj_root.get(), "collapsed", collapsed);
    event_mark_non_writable(obj_root.get(), "startContainer");
    event_mark_non_writable(obj_root.get(), "startOffset");
    event_mark_non_writable(obj_root.get(), "endContainer");
    event_mark_non_writable(obj_root.get(), "endOffset");
    event_mark_non_writable(obj_root.get(), "collapsed");
    return obj_root.get();
}

static Item js_input_event_get_target_ranges(Item* args, int argc);
static void js_input_event_install_target_ranges(Item ev, Item target_ranges);

static Item js_input_event_snapshot_range(Item range) {
    RootFrame roots(2);
    Rooted<Item> range_root(roots, range);
    Rooted<Item> init_root(roots, js_new_object());
    event_set_item(init_root.get(), "startContainer",
        init_item(range_root.get(), "startContainer"));
    event_set_int(init_root.get(), "startOffset",
        init_int(range_root.get(), "startOffset", 0));
    event_set_item(init_root.get(), "endContainer",
        init_item(range_root.get(), "endContainer"));
    event_set_int(init_root.get(), "endOffset",
        init_int(range_root.get(), "endOffset", 0));
    return js_ctor_static_range_fn(init_root.get());
}

static bool js_input_event_is_static_range(Item range) {
    if (get_type_id(range) != LMD_TYPE_MAP) return false;
    return js_class_id(range) == JS_CLASS_STATIC_RANGE;
}
JS_FORWARD_STATIC_ITEM(js_input_event_throw_dom_exception, (const char* name, const char* message), js_throw_named_error_text, (name ? name : "InvalidStateError", message ? message : ""))

static Item js_input_event_live_target_ranges(Item target_ranges) {
    RootFrame roots(3);
    Rooted<Item> source_root(roots, target_ranges);
    Rooted<Item> ranges_root(roots, js_array_new(0));
    Rooted<Item> range_root(roots, ItemNull);
    if (get_type_id(source_root.get()) != LMD_TYPE_ARRAY) {
        return ranges_root.get();
    }

    int64_t len = js_array_length(source_root.get());
    for (int64_t i = 0; i < len; i++) {
        range_root.set(js_elements_get_int(source_root.get(), i));
        TypeId range_type = get_type_id(range_root.get());
        if (range_type != LMD_TYPE_MAP &&
            range_type != LMD_TYPE_VMAP) {
            continue;
        }
        Item start_container = init_item(range_root.get(), "startContainer");
        Item end_container = init_item(range_root.get(), "endContainer");
        bool static_range = js_input_event_is_static_range(range_root.get());
        bool static_range_has_dom_boundary =
            dom_unwrap_element(start_container) ||
            dom_unwrap_element(end_container);
        if (static_range && !static_range_has_dom_boundary) {
            js_array_push(ranges_root.get(),
                js_input_event_snapshot_range(range_root.get()));
            continue;
        }
        const char* exc = nullptr;
        JS_ASSIGN_OR_RETURN(live_range, dom_create_live_range_from_boundaries(
            start_container,
            init_int(range_root.get(), "startOffset", 0),
            end_container,
            init_int(range_root.get(), "endOffset", 0),
            &exc));
        if (live_range.item == ItemNull.item) {
            return js_input_event_throw_dom_exception(exc ? exc : "InvalidStateError",
                "Invalid InputEvent targetRanges boundary");
        }
        js_array_push(ranges_root.get(), live_range);
    }
    return ranges_root.get();
}

extern "C" Item js_ctor_input_event_fn(Item type_arg, Item init_arg) {
    RootFrame roots(4);
    Rooted<Item> type_root(roots, type_arg);
    Rooted<Item> init_root(roots, init_arg);
    Rooted<Item> event_root(roots, build_ui_event(fn_to_cstr(type_root.get()),
        init_root.get(), "InputEvent"));
    if (item_is_error(event_root.get())) return event_root.get();
    event_set_item(event_root.get(), "data",
        init_nullable_str_item(init_root.get(), "data"));
    event_set_str(event_root.get(), "inputType",
        init_str(init_root.get(), "inputType", ""));
    event_set_bool(event_root.get(), "isComposing",
        init_bool(init_root.get(), "isComposing", false));
    event_set_item(event_root.get(), "dataTransfer",
        init_item(init_root.get(), "dataTransfer"));
    Rooted<Item> ranges_root(roots, js_input_event_live_target_ranges(
        init_item(init_root.get(), "targetRanges")));
    if (item_is_error(ranges_root.get())) return ranges_root.get();
    js_input_event_install_target_ranges(event_root.get(), ranges_root.get());
    return event_root.get();
}

extern "C" Item js_ctor_pointer_event_fn(Item type_arg, Item init_arg) {
    JS_ASSIGN_OR_RETURN(ev, js_ctor_mouse_event_with_class(type_arg, init_arg,
        "PointerEvent"));
    event_set_int(ev, "pointerId", init_int(init_arg, "pointerId", 0));
    event_set_double(ev, "width",  init_double(init_arg, "width", 1.0));
    event_set_double(ev, "height", init_double(init_arg, "height", 1.0));
    event_set_double(ev, "pressure", init_double(init_arg, "pressure", 0.0));
    event_set_double(ev, "tangentialPressure", init_double(init_arg, "tangentialPressure", 0.0));
    event_set_int(ev, "tiltX", init_int(init_arg, "tiltX", 0));
    event_set_int(ev, "tiltY", init_int(init_arg, "tiltY", 0));
    event_set_int(ev, "twist", init_int(init_arg, "twist", 0));
    event_set_str(ev, "pointerType", init_str(init_arg, "pointerType", ""));
    event_set_bool(ev, "isPrimary",  init_bool(init_arg, "isPrimary", false));
    return ev;
}

extern "C" Item js_ctor_touch_event_fn(Item type_arg, Item init_arg) {
    JS_ASSIGN_OR_RETURN(ev, build_ui_event(fn_to_cstr(type_arg), init_arg, "TouchEvent"));
    stamp_modifiers(ev, init_arg);
    event_set_item(ev, "touches", init_item(init_arg, "touches"));
    event_set_item(ev, "targetTouches", init_item(init_arg, "targetTouches"));
    event_set_item(ev, "changedTouches", init_item(init_arg, "changedTouches"));
    return ev;
}

static Item js_ctor_string_event(Item type_arg, Item init_arg, JsClass class_id,
                                 const char* name_key, bool timing) {
    RootFrame roots(3);
    Rooted<Item> type_root(roots, type_arg);
    Rooted<Item> init_root(roots, init_arg);
    Rooted<Item> event_root(roots, js_create_event_init_with_class(fn_to_cstr(type_root.get()),
        init_bool(init_root.get(), "bubbles", false),
        init_bool(init_root.get(), "cancelable", false),
        init_bool(init_root.get(), "composed", false), class_id));
    // Subclass property writes allocate after the Event initializer's root
    // frame closes, so the partially built receiver needs its own precise root (D6.4.3).
    Item ev = event_root.get();
    event_set_str(ev, name_key, init_str(init_root.get(), name_key, ""));
    if (timing) {
        event_set_double(ev, "elapsedTime", init_double(init_root.get(), "elapsedTime", 0.0));
        event_set_str(ev, "pseudoElement", init_str(init_root.get(), "pseudoElement", ""));
    }
    return ev;
}

#define JS_DOM_TIMING_EVENT_CTOR(name, class_id, property_name) \
    extern "C" Item name(Item type_arg, Item init_arg) { \
        return js_ctor_string_event(type_arg, init_arg, class_id, property_name, true); \
    }
JS_DOM_TIMING_EVENT_CTOR(js_ctor_transition_event_fn,
    JS_CLASS_TRANSITION_EVENT, "propertyName")
JS_DOM_TIMING_EVENT_CTOR(js_ctor_animation_event_fn,
    JS_CLASS_ANIMATION_EVENT, "animationName")
extern "C" Item js_ctor_webgl_context_event_fn(Item type_arg, Item init_arg) {
    return js_ctor_string_event(type_arg, init_arg, JS_CLASS_WEBGL_CONTEXT_EVENT, "statusMessage", false);
}
#undef JS_DOM_TIMING_EVENT_CTOR
#undef JS_DOM_UI_EVENT_CTOR

Item js_ctor_content_visibility_auto_state_change_event(Item type_arg, Item init_arg) {
    RootFrame roots(4);
    Rooted<Item> type(roots, type_arg), init(roots, init_arg);
    Rooted<Item> event(roots, ItemNull), member(roots, ItemNull);
    type.set(js_to_string(type.get()));
    JS_RETURN_IF_ERROR(type.get());
    bool absent = !init.get().item || get_type_id(init.get()) == LMD_TYPE_UNDEFINED ||
        get_type_id(init.get()) == LMD_TYPE_NULL;
    if (!absent && !js_is_object_value(init.get()))
        return dom_realm_throw_type_error("EventInit must be an object");
    const char* fields[] = {"bubbles", "cancelable", "composed", "skipped"};
    bool values[4] = {};
    for (size_t i = 0; !absent && i < 4; i++) {
        member.set(dom_realm_get_name(init.get(), fields[i]));
        JS_RETURN_IF_ERROR(member.get());
        values[i] = js_is_truthy(member.get());
    }
    event.set(js_create_event_init_with_class(fn_to_cstr(type.get()), values[0],
        values[1], values[2], JS_CLASS_CONTENT_VISIBILITY_AUTO_STATE_CHANGE_EVENT));
    // D6.3.3: keep the receiver rooted while attaching its traced readonly payload.
    if (!dom_event_host_set_payload(event.get(), Item{.item = b2it(values[3])}))
        return ItemError;
    return event.get();
}

static Item content_visibility_event_skipped(Item, Item receiver, Item*, int, uint64_t*) {
    Item value = dom_event_host_payload(receiver, JS_CLASS_CONTENT_VISIBILITY_AUTO_STATE_CHANGE_EVENT);
    return get_type_id(value) == LMD_TYPE_BOOL ? value
        : dom_realm_throw_type_error("Illegal ContentVisibilityAutoStateChangeEvent receiver");
}

void dom_install_event_payload_getters(Item prototype, const char* const* fields,
        size_t count, JsNativeCallBody getter) {
    RootFrame roots(3);
    Rooted<Item> object(roots, prototype), key(roots, ItemNull), function(roots, ItemNull);
    for (size_t slot = 0; slot < count; slot++) {
        key.set(js_name_item(fields[slot]));
        function.set(js_new_native_payload_function(getter, slot, 0));
        js_set_function_name(function.get(), key.get());
        dom_realm_install_accessor(object.get(), key.get(), function.get(), ItemNull, 0);
    }
}

void js_content_visibility_event_install_prototype(Item prototype) {
    static const char* const fields[] = {"skipped"};
    dom_install_event_payload_getters(prototype, fields, 1, content_visibility_event_skipped);
}

static Item event_array_payload(Item receiver, JsClass cls, int count) {
    Item state = dom_event_host_payload(receiver, cls);
    if (get_type_id(state) != LMD_TYPE_ARRAY || js_array_length(state) != count)
        return dom_realm_throw_type_error("Illegal event receiver");
    return state;
}

static Item event_read_init_flags(Item input, bool flags[3], const char* error) {
    RootFrame roots(2);
    Rooted<Item> init(roots, input), value(roots, ItemNull);
    bool absent = !input.item || get_type_id(input) == LMD_TYPE_NULL ||
        get_type_id(input) == LMD_TYPE_UNDEFINED;
    if (!absent && !js_is_object_value(input)) return dom_realm_throw_type_error(error);
    static const char* const names[] = {"bubbles", "cancelable", "composed"};
    for (int i = 0; i < 3; i++) {
        value.set(absent ? make_js_undefined() : read_init(init.get(), names[i]));
        JS_RETURN_IF_ERROR(value.get());
        flags[i] = js_is_truthy(value.get());
    }
    return make_js_undefined();
}

static void event_install_to_string_tag(Item prototype, const char* name) {
    RootFrame roots(2);
    Rooted<Item> object(roots, prototype), key(roots, js_well_known_symbol_key(4));
    dom_realm_set(object.get(), key.get(), js_name_item(name));
    js_mark_non_writable(object.get(), key.get());
    js_mark_non_enumerable(object.get(), key.get());
}

static Item create_payload_event(const char* type, const bool flags[3], JsClass cls,
                                 Item payload, bool trusted) {
    RootFrame roots(2);
    Rooted<Item> value(roots, payload);
    // Native dispatch may run inside an unrelated constructor such as FormData.
    // Script constructors apply their explicit newTarget through the intrinsic catalog.
    Rooted<Item> event(roots, js_create_event_init_with_class(
        type, flags[0], flags[1], flags[2], cls, false));
    JS_RETURN_IF_ERROR(event.get());
    if (!dom_event_host_set_payload(event.get(), value.get())) return ItemError;
    if (trusted) dom_event_host_set_trusted(event.get(), true);
    return event.get();
}

static Item construct_form_event(Item type_arg, Item init_arg, bool form_data) {
    RootFrame roots(3);
    Rooted<Item> type(roots, type_arg), init(roots, init_arg), value(roots, ItemNull);
    type.set(js_to_string(type.get()));
    JS_RETURN_IF_ERROR(type.get());
    bool flags[3];
    JS_RETURN_IF_ERROR(event_read_init_flags(init.get(), flags, "Invalid form event dictionary"));
    if (js_is_object_value(init.get())) {
        value.set(read_init(init.get(), form_data ? "formData" : "submitter"));
        JS_RETURN_IF_ERROR(value.get());
    }
    if (form_data) {
        if (js_class_id(value.get()) != JS_CLASS_FORM_DATA)
            return dom_realm_throw_type_error("FormDataEvent requires a FormData value");
    } else if (get_type_id(value.get()) == LMD_TYPE_NULL ||
               get_type_id(value.get()) == LMD_TYPE_UNDEFINED) {
        // The host returns null for an invalid receiver. Store an absent submitter separately.
        value.set(make_js_undefined());
    } else {
        DomNode* node = (DomNode*)dom_unwrap_element(value.get());
        if (!node || node->node_type != DOM_NODE_ELEMENT ||
            strcmp(dom_element_namespace_uri(node->as_element()), "http://www.w3.org/1999/xhtml"))
            return dom_realm_throw_type_error("SubmitEvent submitter must be an HTMLElement");
    }
    return create_payload_event(fn_to_cstr(type.get()), flags,
        form_data ? JS_CLASS_FORM_DATA_EVENT : JS_CLASS_SUBMIT_EVENT, value.get(), false);
}

Item js_ctor_submit_event_fn(Item type, Item init) {
    return construct_form_event(type, init, false);
}

Item js_ctor_form_data_event_fn(Item type, Item init) {
    return construct_form_event(type, init, true);
}

static Item submit_event_submitter(Item, Item receiver, Item*, int, uint64_t*) {
    Item value = dom_event_host_payload(receiver, JS_CLASS_SUBMIT_EVENT);
    if (get_type_id(value) == LMD_TYPE_NULL)
        return dom_realm_throw_type_error("Illegal SubmitEvent receiver");
    return get_type_id(value) == LMD_TYPE_UNDEFINED ? ItemNull : value;
}

static Item form_data_event_form_data(Item, Item receiver, Item*, int, uint64_t*) {
    Item value = dom_event_host_payload(receiver, JS_CLASS_FORM_DATA_EVENT);
    if (get_type_id(value) == LMD_TYPE_NULL)
        return dom_realm_throw_type_error("Illegal FormDataEvent receiver");
    return value;
}

void js_form_event_install_prototype(Item prototype, bool form_data) {
    RootFrame roots(1);
    Rooted<Item> object(roots, prototype);
    const char* fields[] = {form_data ? "formData" : "submitter"};
    dom_install_event_payload_getters(object.get(), fields, 1,
        form_data ? form_data_event_form_data : submit_event_submitter);
    event_install_to_string_tag(object.get(), form_data ? "FormDataEvent" : "SubmitEvent");
}

Item js_create_native_form_data_event(Item form_data) {
    const bool flags[] = {true, false, false};
    return create_payload_event("formdata", flags, JS_CLASS_FORM_DATA_EVENT, form_data, true);
}

Item dom_dispatch_form_submit_event(Item form, Item submitter) {
    RootFrame roots(2);
    Rooted<Item> target(roots, form);
    const bool flags[] = {true, true, false};
    Rooted<Item> event(roots, create_payload_event("submit", flags, JS_CLASS_SUBMIT_EVENT,
        get_type_id(submitter) == LMD_TYPE_NULL ? make_js_undefined() : submitter, true));
    JS_RETURN_IF_ERROR(event.get());
    return dom_dispatch_event(target.get(), event.get());
}

enum ToggleEventSlot { TOGGLE_NEW_STATE, TOGGLE_OLD_STATE, TOGGLE_SOURCE, TOGGLE_SLOT_COUNT };
static const char* const toggle_event_fields[] = {"newState", "oldState", "source"};

static Item event_retargeted_source(Item receiver, Item value) {
    if (get_type_id(value) == LMD_TYPE_NULL) return value;
    RootFrame roots(2);
    Rooted<Item> source(roots, value), event(roots, receiver);
    DomNode* node = (DomNode*)dom_unwrap_element(source.get());
    DomNode* against = (DomNode*)dom_unwrap_element(
        dom_realm_get_cstr(event.get(), "currentTarget"));
    DomNode* adjusted = dom_retarget_node(node, dom_shadow_root(node), against);
    return adjusted == node ? source.get() : dom_wrap_element(adjusted->as_element());
}

static Item event_element_source(Item value, const char* error) {
    TypeId kind = get_type_id(value);
    if (kind == LMD_TYPE_UNDEFINED || kind == LMD_TYPE_NULL) return ItemNull;
    DomNode* node = (DomNode*)dom_unwrap_element(value);
    return node && node->node_type == DOM_NODE_ELEMENT ? value : dom_realm_throw_type_error(error);
}

static Item toggle_event_getter(Item callee, Item receiver, Item*, int, uint64_t*) {
    JS_ASSIGN_OR_RETURN(payload, event_array_payload(receiver, JS_CLASS_TOGGLE_EVENT, TOGGLE_SLOT_COUNT));
    uint64_t slot = js_fn_native((JsFunction*)callee.function)->target.bits;
    Item value = js_elements_get_int(payload, slot);
    return slot == TOGGLE_SOURCE ? event_retargeted_source(receiver, value) : value;
}

void js_toggle_event_install_prototype(Item prototype) {
    RootFrame roots(1);
    Rooted<Item> object(roots, prototype);
    dom_install_event_payload_getters(object.get(), toggle_event_fields, TOGGLE_SLOT_COUNT,
        toggle_event_getter);
    event_install_to_string_tag(object.get(), "ToggleEvent");
}

Item js_ctor_toggle_event_fn(Item type_arg, Item init_arg) {
    RootFrame roots(4);
    Rooted<Item> type(roots, type_arg), init(roots, init_arg), member(roots, ItemNull);
    Rooted<Item> payload(roots, js_array_new(0));
    type.set(js_to_string(type.get()));
    JS_RETURN_IF_ERROR(type.get());
    bool flags[3];
    JS_RETURN_IF_ERROR(event_read_init_flags(init.get(), flags, "Invalid ToggleEventInit"));
    for (int slot = 0; slot < TOGGLE_SLOT_COUNT; slot++) {
        member.set(js_is_object_value(init.get())
            ? read_init(init.get(), toggle_event_fields[slot]) : make_js_undefined());
        JS_RETURN_IF_ERROR(member.get());
        TypeId kind = get_type_id(member.get());
        if (slot == TOGGLE_SOURCE) {
            member.set(event_element_source(member.get(), "ToggleEvent source must be an Element"));
        } else {
            member.set(kind == LMD_TYPE_UNDEFINED ? js_name_item("") : js_to_string(member.get()));
        }
        JS_RETURN_IF_ERROR(member.get());
        JS_RETURN_IF_ERROR(js_array_push(payload.get(), member.get()));
    }
    return create_payload_event(fn_to_cstr(type.get()), flags, JS_CLASS_TOGGLE_EVENT,
        payload.get(), false);
}

Item js_create_native_toggle_event(const char* type, bool old_open, bool new_open,
                                   bool cancelable, Item source) {
    RootFrame roots(2);
    Rooted<Item> origin(roots, source), payload(roots, js_array_new(0));
    JS_RETURN_IF_ERROR(js_array_push(payload.get(), js_name_item(new_open ? "open" : "closed")));
    JS_RETURN_IF_ERROR(js_array_push(payload.get(), js_name_item(old_open ? "open" : "closed")));
    JS_RETURN_IF_ERROR(js_array_push(payload.get(), origin.get()));
    const bool flags[] = {false, cancelable, false};
    return create_payload_event(type, flags, JS_CLASS_TOGGLE_EVENT, payload.get(), true);
}

enum CommandEventSlot { COMMAND_VALUE, COMMAND_SOURCE, COMMAND_SLOT_COUNT };
static const char* const command_event_fields[] = {"command", "source"};

static Item command_event_getter(Item callee, Item receiver, Item*, int, uint64_t*) {
    JS_ASSIGN_OR_RETURN(payload, event_array_payload(receiver, JS_CLASS_COMMAND_EVENT, COMMAND_SLOT_COUNT));
    uint64_t slot = js_fn_native((JsFunction*)callee.function)->target.bits;
    Item value = js_elements_get_int(payload, slot);
    return slot == COMMAND_SOURCE ? event_retargeted_source(receiver, value) : value;
}

void js_command_event_install_prototype(Item prototype) {
    RootFrame roots(1);
    Rooted<Item> object(roots, prototype);
    dom_install_event_payload_getters(object.get(), command_event_fields, COMMAND_SLOT_COUNT,
        command_event_getter);
    event_install_to_string_tag(object.get(), "CommandEvent");
}

static Item create_command_event(const char* type, const bool flags[3], Item command,
                                 Item source, bool trusted) {
    RootFrame roots(3);
    Rooted<Item> value(roots, command), origin(roots, source), payload(roots, js_array_new(0));
    JS_RETURN_IF_ERROR(js_array_push(payload.get(), value.get()));
    JS_RETURN_IF_ERROR(js_array_push(payload.get(), origin.get()));
    return create_payload_event(type, flags, JS_CLASS_COMMAND_EVENT, payload.get(), trusted);
}

Item js_create_native_command_event(Item command, Item source) {
    const bool flags[] = {false, true, false};
    return create_command_event("command", flags, command, source, true);
}

Item js_ctor_command_event_fn(Item type_arg, Item init_arg) {
    RootFrame roots(4);
    Rooted<Item> type(roots, type_arg), init(roots, init_arg);
    Rooted<Item> command(roots, js_name_item("")), source(roots, ItemNull);
    type.set(js_to_string(type.get()));
    JS_RETURN_IF_ERROR(type.get());
    bool flags[3];
    JS_RETURN_IF_ERROR(event_read_init_flags(init.get(), flags, "Invalid CommandEventInit"));
    if (js_is_object_value(init.get())) {
        command.set(read_init(init.get(), command_event_fields[COMMAND_VALUE]));
        JS_RETURN_IF_ERROR(command.get());
        command.set(get_type_id(command.get()) == LMD_TYPE_UNDEFINED ? js_name_item("") : js_to_string(command.get()));
        JS_RETURN_IF_ERROR(command.get());
        source.set(read_init(init.get(), command_event_fields[COMMAND_SOURCE]));
        JS_RETURN_IF_ERROR(source.get());
        source.set(event_element_source(source.get(), "CommandEvent source must be an Element"));
        JS_RETURN_IF_ERROR(source.get());
    }
    return create_command_event(fn_to_cstr(type.get()), flags, command.get(), source.get(), false);
}

static const char* const progress_event_fields[] = {"lengthComputable", "loaded", "total"};
static constexpr int progress_event_field_count =
    sizeof(progress_event_fields) / sizeof(progress_event_fields[0]);

static Item progress_event_getter(Item callee, Item receiver, Item*, int, uint64_t*) {
    JS_ASSIGN_OR_RETURN(payload, event_array_payload(receiver, JS_CLASS_PROGRESS_EVENT,
        progress_event_field_count));
    return js_elements_get_int(payload, js_fn_native((JsFunction*)callee.function)->target.bits);
}

void js_progress_event_install_prototype(Item prototype) {
    RootFrame roots(1);
    Rooted<Item> object(roots, prototype);
    dom_install_event_payload_getters(object.get(), progress_event_fields,
        progress_event_field_count, progress_event_getter);
    event_install_to_string_tag(object.get(), "ProgressEvent");
}

static Item create_progress_event(const char* type, const bool flags[3], bool computable,
                                  double loaded, double total, bool trusted) {
    RootFrame roots(2);
    Rooted<Item> payload(roots, js_array_new(0)), value(roots, ItemNull);
    JS_RETURN_IF_ERROR(js_array_push(payload.get(), (Item){.item = b2it(computable)}));
    const double numbers[] = {loaded, total};
    for (double number : numbers) {
        value.set(js_make_number(number));
        JS_RETURN_IF_ERROR(js_array_push(payload.get(), value.get()));
    }
    return create_payload_event(type, flags, JS_CLASS_PROGRESS_EVENT, payload.get(), trusted);
}

Item js_create_native_progress_event(const char* type, double loaded, double total) {
    const bool flags[] = {false, false, false};
    return create_progress_event(type, flags, total != 0, loaded, total, true);
}

Item js_ctor_progress_event_fn(Item type_arg, Item init_arg) {
    RootFrame roots(3);
    Rooted<Item> type(roots, type_arg), init(roots, init_arg), value(roots, ItemNull);
    type.set(js_to_string(type.get()));
    JS_RETURN_IF_ERROR(type.get());
    bool flags[3];
    JS_RETURN_IF_ERROR(event_read_init_flags(init.get(), flags, "Invalid ProgressEventInit"));
    bool computable = false;
    double numbers[2] = {};
    if (js_is_object_value(init.get())) {
        // Read inherited flags first, then the local members in Web IDL order.
        value.set(read_init(init.get(), progress_event_fields[0]));
        JS_RETURN_IF_ERROR(value.get());
        computable = js_is_truthy(value.get());
        for (int slot = 1; slot < progress_event_field_count; slot++) {
            value.set(read_init(init.get(), progress_event_fields[slot]));
            JS_RETURN_IF_ERROR(value.get());
            if (get_type_id(value.get()) == LMD_TYPE_UNDEFINED) continue;
            value.set(js_to_number(value.get()));
            JS_RETURN_IF_ERROR(value.get());
            double number = js_get_number(value.get());
            if (!isfinite(number)) return dom_realm_throw_type_error("ProgressEvent requires finite numbers");
            numbers[slot - 1] = number;
        }
    }
    return create_progress_event(fn_to_cstr(type.get()), flags, computable,
        numbers[0], numbers[1], false);
}

// event payloads remain traced independently of author-visible properties (D6.3.3).
static const char* const security_policy_event_fields[] = {
    "blockedURI", "columnNumber", "disposition", "documentURI", "effectiveDirective",
    "lineNumber", "originalPolicy", "referrer", "sample", "sourceFile", "statusCode", "violatedDirective"
};

static Item security_policy_event_getter(Item callee, Item receiver, Item*, int, uint64_t*) {
    JS_ASSIGN_OR_RETURN(payload, event_array_payload(receiver, JS_CLASS_SECURITY_POLICY_VIOLATION_EVENT,
        sizeof(security_policy_event_fields) / sizeof(security_policy_event_fields[0])));
    return js_elements_get_int(payload, js_fn_native((JsFunction*)callee.function)->target.bits);
}

void js_security_policy_violation_event_install_prototype(Item prototype) {
    RootFrame roots(2);
    Rooted<Item> object(roots, prototype), key(roots, ItemNull);
    dom_install_event_payload_getters(object.get(), security_policy_event_fields,
        sizeof(security_policy_event_fields) / sizeof(security_policy_event_fields[0]),
        security_policy_event_getter);
    event_install_to_string_tag(object.get(), "SecurityPolicyViolationEvent");
}

Item js_ctor_security_policy_violation_event(Item type_arg, Item init_arg) {
    RootFrame roots(5);
    Rooted<Item> type(roots, type_arg), init(roots, init_arg), value(roots, ItemNull);
    Rooted<Item> payload(roots, ItemNull), event(roots, ItemNull);
    type.set(js_to_string(type.get()));
    JS_RETURN_IF_ERROR(type.get());
    bool absent = !init.get().item || get_type_id(init.get()) == LMD_TYPE_NULL ||
        get_type_id(init.get()) == LMD_TYPE_UNDEFINED;
    bool flags[3] = {};
    JS_RETURN_IF_ERROR(event_read_init_flags(init.get(), flags, "Invalid SecurityPolicyViolationEventInit"));
    payload.set(js_array_new(0));
    // WebIDL dictionaries read inherited flags first, then members in name order.
    for (const char* field : security_policy_event_fields) {
        value.set(absent ? make_js_undefined() : read_init(init.get(), field));
        JS_RETURN_IF_ERROR(value.get());
        bool missing = get_type_id(value.get()) == LMD_TYPE_UNDEFINED;
        if (!strcmp(field, "columnNumber") || !strcmp(field, "lineNumber") || !strcmp(field, "statusCode")) {
            value.set(missing ? (Item){.item = i2it(0)} : js_to_number(value.get()));
            JS_RETURN_IF_ERROR(value.get());
            uint32_t number = (uint32_t)js_to_int32(js_get_number(value.get()));
            if (!strcmp(field, "statusCode")) number &= 0xffff;
            value.set((Item){.item = i2it((int64_t)number)});
        } else {
            value.set(missing ? js_name_item(!strcmp(field, "disposition") ? "enforce" : "") : js_to_string(value.get()));
            JS_RETURN_IF_ERROR(value.get());
            if (!strcmp(field, "disposition")) {
                const char* text = fn_to_cstr(value.get());
                if (strcmp(text, "enforce") && strcmp(text, "report"))
                    return dom_realm_throw_type_error("Invalid SecurityPolicyViolationEvent disposition");
            } else if (!strcmp(field, "blockedURI") || !strcmp(field, "documentURI") ||
                    !strcmp(field, "referrer") || !strcmp(field, "sourceFile")) {
                value.set(js_intrinsic_string_to_well_formed_body(ItemNull, value.get(), nullptr, 0, nullptr));
                JS_RETURN_IF_ERROR(value.get());
            }
        }
        JS_RETURN_IF_ERROR(js_array_push(payload.get(), value.get()));
    }
    event.set(js_create_event_init_with_class(fn_to_cstr(type.get()), flags[0], flags[1],
        flags[2], JS_CLASS_SECURITY_POLICY_VIOLATION_EVENT));
    JS_RETURN_IF_ERROR(event.get());
    if (!dom_event_host_set_payload(event.get(), payload.get())) return ItemError;
    return event.get();
}

enum MessageEventSlot {
    MESSAGE_DATA, MESSAGE_ORIGIN, MESSAGE_LAST_ID, MESSAGE_SOURCE, MESSAGE_PORTS,
    MESSAGE_SLOT_COUNT
};
static const char* message_event_fields[] = {"data", "origin", "lastEventId", "source", "ports"};

static Item message_event_state(Item receiver) {
    return event_array_payload(receiver, JS_CLASS_MESSAGE_EVENT, MESSAGE_SLOT_COUNT);
}

static Item message_event_convert_field(int slot, Item input) {
    RootFrame roots(4);
    Rooted<Item> value(roots, input), ports(roots, ItemNull);
    Rooted<Item> iterator(roots, ItemNull), entry(roots, ItemNull);
    bool absent = input.item == 0 || get_type_id(input) == LMD_TYPE_UNDEFINED;
    if (slot == MESSAGE_DATA) return absent ? ItemNull : value.get();
    if (slot == MESSAGE_ORIGIN || slot == MESSAGE_LAST_ID) {
        value.set(absent ? js_name_item("") : js_to_string(value.get()));
        JS_RETURN_IF_ERROR(value.get());
        return slot == MESSAGE_ORIGIN ? js_intrinsic_string_to_well_formed_body(
            ItemNull, value.get(), nullptr, 0, nullptr) : value.get();
    }
    if (slot == MESSAGE_SOURCE) {
        if (absent || get_type_id(value.get()) == LMD_TYPE_NULL) return ItemNull;
        if (value.get().item == dom_realm_global().item ||
                dom_realm_object_has_class(value.get(), JS_CLASS_MESSAGE_PORT)) return value.get();
        return dom_realm_throw_type_error("MessageEvent source must be a Window or MessagePort");
    }
    ports.set(js_array_new(0));
    if (!absent) {
        if (!js_is_object_value(value.get()))
            return dom_realm_throw_type_error("MessageEvent ports must be a sequence");
        iterator.set(js_get_iterator(value.get()));
        JS_RETURN_IF_ERROR(iterator.get());
        for (;;) {
            entry.set(js_iterator_step(iterator.get()));
            JS_RETURN_IF_ERROR(entry.get());
            if (entry.get().item == JS_ITER_DONE_SENTINEL) break;
            if (!dom_realm_object_has_class(entry.get(), JS_CLASS_MESSAGE_PORT))
                return dom_realm_throw_type_error("MessageEvent ports must contain MessagePort values");
            JS_RETURN_IF_ERROR(js_array_push(ports.get(), entry.get()));
        }
    }
    JS_RETURN_IF_ERROR(js_object_freeze(ports.get()));
    return ports.get();
}

static Item message_event_getter(Item callee, Item receiver, Item*, int, uint64_t*) {
    JS_ASSIGN_OR_RETURN(state, message_event_state(receiver));
    int slot = (int)js_fn_native((JsFunction*)callee.function)->target.bits;
    return js_elements_get_int(state, slot);
}

static Item message_event_init(Item, Item receiver, Item* args, int argc, uint64_t*) {
    RootFrame roots(4);
    Rooted<Item> event(roots, receiver), state(roots, message_event_state(receiver));
    Rooted<Item> type(roots, ItemNull), value(roots, ItemNull);
    JS_RETURN_IF_ERROR(state.get());
    if (argc < 1) return dom_realm_throw_type_error("initMessageEvent requires a type argument");
    type.set(js_to_string(args[0]));
    JS_RETURN_IF_ERROR(type.get());
    state.set(js_array_new(0));
    // IDL positional arguments convert before any mutation, including dispatch-time no-ops.
    for (int slot = 0; slot < MESSAGE_SLOT_COUNT; slot++) {
        int argument = slot + 3;
        value.set(message_event_convert_field(slot,
            argc > argument ? args[argument] : make_js_undefined()));
        JS_RETURN_IF_ERROR(value.get());
        JS_RETURN_IF_ERROR(js_array_push(state.get(), value.get()));
    }
    if (!event_flag_get(event.get(), "__dispatch_flag")) {
        Item init_args[] = {type.get(), argc > 1 ? args[1] : make_js_undefined(),
            argc > 2 ? args[2] : make_js_undefined()};
        Item ignored = ItemNull;
        dom_event_host_call(event.get(), "initEvent", init_args, 3, &ignored);
        if (!dom_event_host_set_payload(event.get(), state.get())) return ItemError;
    }
    return make_js_undefined();
}

void js_message_event_install_prototype(Item prototype) {
    RootFrame roots(3);
    Rooted<Item> object(roots, prototype), key(roots, ItemNull), function(roots, ItemNull);
    dom_install_event_payload_getters(object.get(), message_event_fields, MESSAGE_SLOT_COUNT, message_event_getter);
    function.set(js_new_native_payload_function(message_event_init, 0, 1));
    js_set_function_name(function.get(), js_name_item("initMessageEvent"));
    dom_realm_set_cstr(object.get(), "initMessageEvent", function.get());
    event_install_to_string_tag(object.get(), "MessageEvent");
}

static Item message_event_construct(Item type_arg, Item init_arg, const uint64_t* delivery_data) {
    RootFrame roots(6);
    Rooted<Item> type(roots, type_arg), init(roots, init_arg);
    Rooted<Item> state(roots, ItemNull), value(roots, ItemNull), event(roots, ItemNull);
    Rooted<Item> data(roots, delivery_data ? Item{.item = *delivery_data} : ItemNull);
    type.set(js_to_string(type.get()));
    JS_RETURN_IF_ERROR(type.get());
    bool flags[3];
    JS_RETURN_IF_ERROR(event_read_init_flags(init.get(), flags, "Invalid MessageEventInit"));
    state.set(js_array_new(MESSAGE_SLOT_COUNT));
    // inherited dictionary members precede the subclass's alphabetically ordered members.
    static const int order[] = {MESSAGE_DATA, MESSAGE_LAST_ID, MESSAGE_ORIGIN, MESSAGE_PORTS, MESSAGE_SOURCE};
    for (int slot : order) {
        if (slot == MESSAGE_DATA && delivery_data) {
            // transport data bypasses dictionary defaults; undefined is a valid payload.
            value.set(data.get());
        } else {
            value.set(read_init(init.get(), message_event_fields[slot]));
            JS_RETURN_IF_ERROR(value.get());
            if (!js_is_object_value(init.get())) value.set(make_js_undefined());
            value.set(message_event_convert_field(slot, value.get()));
        }
        JS_RETURN_IF_ERROR(value.get());
        JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), slot, value.get()));
    }
    event.set(js_create_event_init_with_class(fn_to_cstr(type.get()), flags[0],
        flags[1], flags[2], JS_CLASS_MESSAGE_EVENT));
    JS_RETURN_IF_ERROR(event.get());
    if (!dom_event_host_set_payload(event.get(), state.get())) return ItemError;
    return event.get();
}

Item js_ctor_message_event_fn(Item type_arg, Item init_arg) {
    return message_event_construct(type_arg, init_arg, nullptr);
}

Item js_create_message_event(const char* type, Item data, Item source, Item origin) {
    RootFrame roots(5);
    Rooted<Item> data_root(roots, data), source_root(roots, source), origin_root(roots, origin);
    Rooted<Item> init(roots, js_new_object()), type_root(roots, js_name_item(type));
    dom_realm_set_cstr(init.get(), "source", source_root.get());
    if (get_type_id(origin_root.get()) != LMD_TYPE_NULL)
        dom_realm_set_cstr(init.get(), "origin", origin_root.get());
    return message_event_construct(type_root.get(), init.get(), data_root.home());
}

enum StorageEventSlot { STORAGE_KEY, STORAGE_NEW_VALUE, STORAGE_OLD_VALUE, STORAGE_AREA,
    STORAGE_URL, STORAGE_SLOT_COUNT };
static const char* const storage_event_fields[] = {"key", "newValue", "oldValue", "storageArea", "url"};

static Item storage_event_convert_field(int slot, Item input) {
    bool absent = !input.item || get_type_id(input) == LMD_TYPE_UNDEFINED;
    if (slot == STORAGE_AREA) {
        if (absent || get_type_id(input) == LMD_TYPE_NULL) return ItemNull;
        if (!dom_storage_is_object(input)) return dom_realm_throw_type_error("storageArea must be Storage or null");
        return input;
    }
    if (slot != STORAGE_URL && (absent || get_type_id(input) == LMD_TYPE_NULL)) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> value(roots, absent ? js_name_item("") : js_to_string(input));
    JS_RETURN_IF_ERROR(value.get());
    return slot == STORAGE_URL ? js_intrinsic_string_to_well_formed_body(
        ItemNull, value.get(), nullptr, 0, nullptr) : value.get();
}

static Item storage_event_getter(Item callee, Item receiver, Item*, int, uint64_t*) {
    JS_ASSIGN_OR_RETURN(state, event_array_payload(receiver, JS_CLASS_STORAGE_EVENT, STORAGE_SLOT_COUNT));
    return js_elements_get_int(state, js_fn_native((JsFunction*)callee.function)->target.bits);
}

static Item storage_event_init(Item, Item receiver, Item* args, int argc, uint64_t*) {
    RootFrame roots(4);
    Rooted<Item> event(roots, receiver), state(roots, event_array_payload(receiver,
        JS_CLASS_STORAGE_EVENT, STORAGE_SLOT_COUNT));
    Rooted<Item> type(roots, ItemNull), value(roots, ItemNull);
    JS_RETURN_IF_ERROR(state.get());
    if (argc < 1) return dom_realm_throw_type_error("initStorageEvent requires a type argument");
    type.set(js_to_string(args[0]));
    JS_RETURN_IF_ERROR(type.get());
    state.set(js_array_new(STORAGE_SLOT_COUNT));
    // legacy positional conversion order differs from dictionary member order.
    static const int order[] = {STORAGE_KEY, STORAGE_OLD_VALUE, STORAGE_NEW_VALUE, STORAGE_URL, STORAGE_AREA};
    for (int argument = 0; argument < STORAGE_SLOT_COUNT; argument++) {
        int slot = order[argument];
        value.set(storage_event_convert_field(slot, argc > argument + 3 ? args[argument + 3] : make_js_undefined()));
        JS_RETURN_IF_ERROR(value.get());
        JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), slot, value.get()));
    }
    if (!event_flag_get(event.get(), "__dispatch_flag")) {
        Item init_args[] = {type.get(), argc > 1 ? args[1] : make_js_undefined(),
            argc > 2 ? args[2] : make_js_undefined()};
        Item ignored = ItemNull;
        dom_event_host_call(event.get(), "initEvent", init_args, 3, &ignored);
        if (!dom_event_host_set_payload(event.get(), state.get())) return ItemError;
    }
    return make_js_undefined();
}

void js_storage_event_install_prototype(Item prototype) {
    RootFrame roots(2);
    Rooted<Item> object(roots, prototype), function(roots,
        js_new_native_payload_function(storage_event_init, 0, 1));
    dom_install_event_payload_getters(object.get(), storage_event_fields, STORAGE_SLOT_COUNT, storage_event_getter);
    js_set_function_name(function.get(), js_name_item("initStorageEvent"));
    dom_realm_set_cstr(object.get(), "initStorageEvent", function.get());
    event_install_to_string_tag(object.get(), "StorageEvent");
}

Item js_ctor_storage_event_fn(Item type_arg, Item init_arg) {
    RootFrame roots(5);
    Rooted<Item> type(roots, type_arg), init(roots, init_arg), value(roots, ItemNull);
    Rooted<Item> state(roots, ItemNull), event(roots, ItemNull);
    type.set(js_to_string(type.get()));
    JS_RETURN_IF_ERROR(type.get());
    bool flags[3];
    JS_RETURN_IF_ERROR(event_read_init_flags(init.get(), flags, "Invalid StorageEventInit"));
    state.set(js_array_new(STORAGE_SLOT_COUNT));
    for (int slot = 0; slot < STORAGE_SLOT_COUNT; slot++) {
        value.set(js_is_object_value(init.get()) ? read_init(init.get(), storage_event_fields[slot]) : make_js_undefined());
        JS_RETURN_IF_ERROR(value.get());
        value.set(storage_event_convert_field(slot, value.get()));
        JS_RETURN_IF_ERROR(value.get());
        JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), slot, value.get()));
    }
    event.set(js_create_event_init_with_class(fn_to_cstr(type.get()), flags[0], flags[1], flags[2], JS_CLASS_STORAGE_EVENT));
    JS_RETURN_IF_ERROR(event.get());
    if (!dom_event_host_set_payload(event.get(), state.get())) return ItemError;
    return event.get();
}

// Build a synthetic click MouseEvent (composed=true, bubbles=true, cancelable=true)
// for `HTMLElement.prototype.click()`. Per spec, all coordinate / button fields
// default to 0; modifiers all false; detail = 1.
extern "C" Item js_create_click_mouse_event(void) {
    RootFrame roots(2);
    Rooted<Item> init_root(roots, js_create_native_event_init(true, true, true));
    event_set_int(init_root.get(), "detail", 1);
    Rooted<Item> type_root(roots, js_name_item("click"));
    return js_ctor_mouse_event_fn(type_root.get(), init_root.get());
}

// ============================================================================
// Native event factories — entry points used by the Radiant input bridge.
// All set isTrusted=true (per spec, browser-fired events are trusted) and
// stamp standard EventInit defaults appropriate for each interface.
// ============================================================================

static Item js_create_native_event_init(bool bubbles, bool cancelable,
                                        bool composed) {
    RootFrame roots(1);
    Rooted<Item> init_root(roots, js_new_object());
    event_set_bool(init_root.get(), "bubbles", bubbles);
    event_set_bool(init_root.get(), "cancelable", cancelable);
    event_set_bool(init_root.get(), "composed", composed);
    return init_root.get();
}

static Item js_create_trusted_native_event(const char* type, Item init,
                                           Item (*ctor)(Item, Item)) {
    // name allocation and constructor calls can collect either event carrier.
    RootFrame roots(3);
    Rooted<Item> init_root(roots, init);
    Rooted<Item> type_root(roots, js_name_item(type ? type : ""));
    Rooted<Item> event_root(roots, ctor(type_root.get(), init_root.get()));
    event_set_bool(event_root.get(), "isTrusted", true);
    return event_root.get();
}

Item js_create_native_content_visibility_event(bool skipped) {
    RootFrame roots(1);
    Rooted<Item> init(roots, js_create_native_event_init(false, false, false));
    event_set_bool(init.get(), "skipped", skipped);
    return js_create_trusted_native_event("contentvisibilityautostatechange", init.get(),
        js_ctor_content_visibility_auto_state_change_event);
}

extern "C" Item js_create_native_event(const char* type, bool bubbles,
                                        bool cancelable) {
    RootFrame roots(1);
    Rooted<Item> event_root(roots, js_create_event(type, bubbles, cancelable));
    event_set_bool(event_root.get(), "isTrusted", true);
    return event_root.get();
}

extern "C" Item js_create_native_svg_time_event(const char* type, double detail, double seconds) {
    RootFrame roots(1);
    Rooted<Item> event(roots, js_create_time_event_init(type, detail, dom_realm_global()));
    event_set_bool(event.get(), "isTrusted", true);
    event_set_double(event.get(), "timeStamp", seconds * 1000.0);
    return event.get();
}

static void stamp_modifier_init(Item init, bool ctrl, bool shift, bool alt, bool meta) {
    event_set_bool(init, "ctrlKey",  ctrl);
    event_set_bool(init, "shiftKey", shift);
    event_set_bool(init, "altKey",   alt);
    event_set_bool(init, "metaKey",  meta);
}

static void stamp_client_coordinates(Item init, double client_x, double client_y,
                                     bool include_page) {
    event_set_double(init, "clientX", client_x);
    event_set_double(init, "clientY", client_y);
    event_set_double(init, "screenX", client_x);
    event_set_double(init, "screenY", client_y);
    if (include_page) {
        event_set_double(init, "pageX", client_x);
        event_set_double(init, "pageY", client_y);
    }
}

extern "C" Item js_create_native_mouse_event(const char* type,
    double client_x, double client_y,
    int button, int buttons,
    bool ctrl, bool shift, bool alt, bool meta,
    int detail, Item related_target)
{
    bool boundary_hover = type &&
        (strcmp(type, "mouseenter") == 0 || strcmp(type, "mouseleave") == 0);
    // boundary events target every changed ancestor separately; bubbling
    // would invoke ancestor listeners again (UI Events §4.3.4).
    RootFrame roots(2);
    Rooted<Item> related_root(roots, related_target);
    Rooted<Item> init_root(roots, js_create_native_event_init(
        !boundary_hover, !boundary_hover, !boundary_hover));
    event_set_int(init_root.get(), "detail", detail);
    stamp_client_coordinates(init_root.get(), client_x, client_y, true);
    event_set_int(init_root.get(), "button", button);
    event_set_int(init_root.get(), "buttons", buttons);
    stamp_modifier_init(init_root.get(), ctrl, shift, alt, meta);
    if (related_root.get().item != 0) {
        event_set_item(init_root.get(), "relatedTarget", related_root.get());
    }
    return js_create_trusted_native_event(type, init_root.get(), js_ctor_mouse_event_fn);
}
JS_FORWARD_VOID( js_event_set_timestamp, (Item event, double timestamp_ms), event_set_double, (event, "timeStamp", timestamp_ms))
extern "C" void dom_event_set_movement(Item event, double movement_x, double movement_y) {
    RootFrame roots(1);
    Rooted<Item> retained(roots, event);
    event_set_double(retained.get(), "movementX", movement_x);
    event_set_double(retained.get(), "movementY", movement_y);
}

extern "C" void dom_event_set_offset(Item event, double offset_x, double offset_y) {
    RootFrame roots(1);
    Rooted<Item> retained(roots, event);
    event_set_double(retained.get(), "offsetX", offset_x);
    event_set_double(retained.get(), "offsetY", offset_y);
}

extern "C" Item js_create_native_pointer_event(const char* type,
    double client_x, double client_y,
    int button, int buttons,
    bool ctrl, bool shift, bool alt, bool meta,
    const char* pointer_type, int pointer_id, bool is_primary,
    const DomPointerAxes* axes)
{
    Item init = js_create_native_event_init(true, true, true);
    stamp_client_coordinates(init, client_x, client_y, true);
    event_set_int(init, "button", button);
    event_set_int(init, "buttons", buttons);
    stamp_modifier_init(init, ctrl, shift, alt, meta);
    event_set_int(init, "pointerId", pointer_id);
    event_set_double(init, "width", 1.0);
    event_set_double(init, "height", 1.0);
    // Pointer Events 3 §4.1.2: a device without pressure reports 0.5 while a button is down.
    event_set_double(init, "pressure", axes ? axes->pressure : buttons ? 0.5 : 0.0);
    if (axes) {
        event_set_double(init, "tangentialPressure", axes->tangential_pressure);
        event_set_int(init, "tiltX", (int)lround(axes->tilt_x));
        event_set_int(init, "tiltY", (int)lround(axes->tilt_y));
        event_set_int(init, "twist", (int)lround(axes->twist) % 360);
    }
    event_set_str(init, "pointerType", pointer_type ? pointer_type : "mouse");
    event_set_bool(init, "isPrimary", is_primary);
    return js_create_trusted_native_event(type, init, js_ctor_pointer_event_fn);
}

// PT10 / PE6: an event's pointer samples as f32[N, 7] rows of x, y, pressure, tilt_x, tilt_y,
// twist and time, lambda.paint's stroke sample layout. Time is in seconds on the clock of the
// event's timeStamp, so the last coalesced sample's time is timeStamp / 1000.
static const int64_t DOM_POINTER_SAMPLE_FIELDS = 7;

static ArrayNum* dom_pointer_sample_array(int64_t rows) {
    int64_t shape[2] = {rows, DOM_POINTER_SAMPLE_FIELDS};
    return alloc_ndim_arraynum(ELEM_FLOAT32, 2, shape);
}

extern "C" void dom_event_set_pointer_samples(Item event, const DomPointerSample* samples, int count) {
    if (!samples || count <= 0) return;
    RootFrame roots(2);
    Rooted<Item> event_root(roots, event);
    double now = init_double(event_root.get(), "timeStamp", 0.0) / 1000.0;
    ArrayNum* array = dom_pointer_sample_array(count);
    if (!array) {
        log_error("pointer-samples: cannot allocate %d rows", count);
        return;
    }
    float* rows = (float*)array->data;
    for (int i = 0; i < count; i++) {
        const DomPointerSample& s = samples[i];
        float row[DOM_POINTER_SAMPLE_FIELDS] = {s.x, s.y, s.pressure, s.tilt_x, s.tilt_y, s.twist,
            (float)(now - s.age)};
        memcpy(rows + i * DOM_POINTER_SAMPLE_FIELDS, row, sizeof(row));
    }
    Rooted<Item> rows_root(roots, (Item){.array_num = array});
    dom_realm_set_name(event_root.get(), "__pointer_samples", rows_root.get());
}

// dom.pointer_samples(evt): the samples a native pointer event coalesces, oldest first, this event
// last (PT-O8). Another event with a pointer position (script-created, or from a source that keeps
// no samples) gives its own point as one row; any other event gives no rows.
extern "C" Item dom_core_pointer_samples(Item event) {
    RootFrame roots(1);
    Rooted<Item> event_root(roots, event);
    if (js_event_is_object(event_root.get())) {
        Item stashed = dom_realm_get_name(event_root.get(), "__pointer_samples");
        if (get_type_id(stashed) == LMD_TYPE_ARRAY_NUM) return stashed;
    }
    bool positioned = js_event_is_object(event_root.get()) &&
        init_present(read_init(event_root.get(), "clientX"));
    ArrayNum* array = dom_pointer_sample_array(positioned ? 1 : 0);
    if (!array) return ItemError;
    if (positioned) {
        Item ev = event_root.get();
        double pressure = init_present(read_init(ev, "pressure")) ? init_double(ev, "pressure", 0.0)
            : init_int(ev, "buttons", 0) ? 0.5 : 0.0;
        float row[DOM_POINTER_SAMPLE_FIELDS] = {(float)init_double(ev, "clientX", 0.0),
            (float)init_double(ev, "clientY", 0.0), (float)pressure,
            (float)init_double(ev, "tiltX", 0.0), (float)init_double(ev, "tiltY", 0.0),
            (float)init_double(ev, "twist", 0.0), (float)(init_double(ev, "timeStamp", 0.0) / 1000.0)};
        memcpy(array->data, row, sizeof(row));
    }
    return (Item){.array_num = array};
}

static Item js_create_native_touch_point(double client_x, double client_y) {
    RootFrame roots(1);
    Rooted<Item> touch_root(roots, js_new_object());
    Item touch = touch_root.get();
    event_set_int(touch, "identifier", 1);
    event_set_double(touch, "clientX", client_x);
    event_set_double(touch, "clientY", client_y);
    event_set_double(touch, "pageX", client_x);
    event_set_double(touch, "pageY", client_y);
    event_set_double(touch, "screenX", client_x);
    event_set_double(touch, "screenY", client_y);
    event_set_double(touch, "radiusX", 1.0);
    event_set_double(touch, "radiusY", 1.0);
    event_set_double(touch, "rotationAngle", 0.0);
    event_set_double(touch, "force", 0.5);
    return touch_root.get();
}

extern "C" Item js_create_native_touch_event(const char* type,
    double client_x, double client_y,
    bool ctrl, bool shift, bool alt, bool meta,
    bool is_active, bool cancelable)
{
    RootFrame roots(5);
    Rooted<Item> touch_root(roots, js_create_native_touch_point(client_x, client_y));
    Rooted<Item> touches_root(roots, js_array_new(0));
    Rooted<Item> target_touches_root(roots, js_array_new(0));
    Rooted<Item> changed_touches_root(roots, js_array_new(0));
    if (is_active) {
        js_array_push(touches_root.get(), touch_root.get());
        js_array_push(target_touches_root.get(), touch_root.get());
    }
    js_array_push(changed_touches_root.get(), touch_root.get());

    Rooted<Item> event_root(roots, js_create_event_init_with_class(type ? type : "", true,
        cancelable, true, JS_CLASS_TOUCH_EVENT));
    Item event = event_root.get();
    event_set_item(event, "touches", touches_root.get());
    event_set_item(event, "targetTouches", target_touches_root.get());
    event_set_item(event, "changedTouches", changed_touches_root.get());
    stamp_modifier_init(event, ctrl, shift, alt, meta);
    event_set_bool(event, "isTrusted", true);
    return event_root.get();
}

extern "C" Item js_create_native_css_event(const char* type,
    const char* detail_name, const char* detail_value, double elapsed_time)
{
    Item init = js_create_native_event_init(true, false, false);
    event_set_str(init, detail_name ? detail_name : "propertyName",
                  detail_value ? detail_value : "");
    event_set_double(init, "elapsedTime", elapsed_time);
    event_set_str(init, "pseudoElement", "");
    Item (*ctor)(Item, Item) = detail_name && strcmp(detail_name, "animationName") == 0
        ? js_ctor_animation_event_fn : js_ctor_transition_event_fn;
    return js_create_trusted_native_event(type, init, ctor);
}

extern "C" Item js_create_native_drag_event(const char* type,
    double client_x, double client_y, Item data_transfer,
    bool ctrl, bool shift, bool alt, bool meta)
{
    // DragEvent extends MouseEvent; reuse the MouseEvent ctor for geometry and
    // attach the shared DataTransfer afterward (as js_create_native_input_event
    // stamps fields onto the constructed event). button/buttons=0/1 mirror a
    // primary-button drag.
    Item ev = js_create_native_mouse_event(type, client_x, client_y,
        /*button=*/0, /*buttons=*/1, ctrl, shift, alt, meta,
        /*detail=*/0, ItemNull);
    if (data_transfer.item != 0 && data_transfer.item != ITEM_NULL) {
        event_set_item(ev, "dataTransfer", data_transfer);
    }
    return ev;
}

extern "C" Item js_create_native_keyboard_event(const char* type,
    const char* key, const char* code,
    int legacy_key_code,
    bool ctrl, bool shift, bool alt, bool meta,
    bool repeat)
{
    RootFrame roots(1);
    Rooted<Item> init_root(roots, js_create_native_event_init(true, true, true));
    if (key) event_set_str(init_root.get(), "key", key);
    if (code) event_set_str(init_root.get(), "code", code);
    event_set_int(init_root.get(), "keyCode", legacy_key_code);
    event_set_int(init_root.get(), "which", legacy_key_code);
    event_set_bool(init_root.get(), "repeat", repeat);
    stamp_modifier_init(init_root.get(), ctrl, shift, alt, meta);
    return js_create_trusted_native_event(type, init_root.get(), js_ctor_keyboard_event_fn);
}

extern "C" Item js_create_native_focus_event(const char* type, Item related_target) {
    // focus/blur do NOT bubble; focusin/focusout DO. Caller decides via type.
    bool bubbles = (type && (strcmp(type, "focusin") == 0 || strcmp(type, "focusout") == 0));
    // relatedTarget wrappers have only a weak cache until the init owns them.
    RootFrame roots(2);
    Rooted<Item> related_root(roots, related_target);
    Rooted<Item> init_root(roots, js_create_native_event_init(bubbles, false, true));
    if (related_root.get().item != 0) {
        event_set_item(init_root.get(), "relatedTarget", related_root.get());
    }
    return js_create_trusted_native_event(type, init_root.get(), js_ctor_focus_event_fn);
}

// Radiant_Design_Editable.md §13: Range-backed
// target list for `event.getTargetRanges()`. Script-created InputEvents store
// live Range wrappers so DOM mutations between construction and
// getTargetRanges() are reflected as StaticRange snapshots. Native editing
// events may also stash already-snapshotted StaticRange-shaped maps.
static Item js_input_event_get_target_ranges(Item* args, int argc) {
    (void)args; (void)argc;
    Item ev = dom_realm_receiver();
    if (!js_event_is_object(ev)) return js_array_new(0);
    Item stashed = dom_realm_get_name(ev, "__target_ranges");
    Item ranges = js_array_new(0);
    if (get_type_id(stashed) != LMD_TYPE_ARRAY) return ranges;

    int64_t len = js_array_length(stashed);
    for (int64_t i = 0; i < len; i++) {
        Item range = js_elements_get_int(stashed, i);
        TypeId range_type = get_type_id(range);
        // DOM-backed constructor ranges are promoted to live Range host
        // wrappers so mutations adjust their boundaries. Restricting this
        // snapshot path to plain maps silently dropped every live wrapper.
        if (range_type != LMD_TYPE_MAP &&
            range_type != LMD_TYPE_VMAP) {
            continue;
        }
        js_array_push(ranges, js_input_event_snapshot_range(range));
    }
    return ranges;
}

static void js_input_event_install_target_ranges(Item ev, Item target_ranges) {
    RootFrame roots(4);
    Rooted<Item> event_root(roots, ev);
    Rooted<Item> ranges_root(roots, target_ranges);
    if (get_type_id(ranges_root.get()) != LMD_TYPE_ARRAY) {
        ranges_root.set(js_array_new(0));
    }
    dom_realm_set_name(event_root.get(), "__target_ranges", ranges_root.get());
    Rooted<Item> key_root(roots, js_name_item("getTargetRanges"));
    Rooted<Item> method_root(roots,
        js_new_native_span_function(js_input_event_get_target_ranges));
    dom_realm_set(event_root.get(), key_root.get(), method_root.get());
}

extern "C" Item js_create_native_input_event(const char* type,
    const char* input_type, const char* data,
    bool is_composing, Item data_transfer, Item target_ranges)
{
    // Per Input Events Level 2 §3.2: `beforeinput` is cancelable, `input`
    // is not. Both bubble and are composed.
    bool is_beforeinput = (type && strcmp(type, "beforeinput") == 0);
    RootFrame roots(4);
    Rooted<Item> transfer_root(roots,data_transfer), ranges_root(roots,target_ranges);
    Rooted<Item> init_root(roots,js_create_native_event_init(true,is_beforeinput,true));
    if (data) event_set_str(init_root.get(), "data", data);
    else event_set_item(init_root.get(), "data", ItemNull);
    event_set_str(init_root.get(), "inputType", input_type ? input_type : "");
    event_set_bool(init_root.get(), "isComposing", is_composing);
    if (transfer_root.get().item != 0) {
        event_set_item(init_root.get(), "dataTransfer", transfer_root.get());
    }
    Rooted<Item> event_root(roots,js_create_trusted_native_event(type ? type : "beforeinput",init_root.get(),
                                              js_ctor_input_event_fn));
    // Stash the StaticRange[] snapshot so getTargetRanges() can return it.
    // If caller passed ItemNull, store an empty array — the WPT
    // `input-events-get-target-ranges*` tests expect the method to always
    // return an array (possibly empty), never null.
    js_input_event_install_target_ranges(event_root.get(),ranges_root.get());
    return event_root.get();
}

extern "C" Item js_create_native_wheel_event(const char* type,
    double client_x, double client_y,
    double delta_x, double delta_y,
    int buttons,
    bool ctrl, bool shift, bool alt, bool meta, bool cancelable)
{
    Item init = js_create_native_event_init(true, cancelable, true);
    stamp_client_coordinates(init, client_x, client_y, false);
    event_set_int(init, "buttons", buttons);
    event_set_double(init, "deltaX", delta_x);
    event_set_double(init, "deltaY", delta_y);
    event_set_int(init, "deltaMode", 0); // DOM_DELTA_PIXEL
    stamp_modifier_init(init, ctrl, shift, alt, meta);
    return js_create_trusted_native_event(type ? type : "wheel", init,
                                          js_ctor_wheel_event_fn);
}

// ============================================================================
// Legacy IE-style `window.event` plumbing for the Radiant inline-handler
// (`onclick="..."`) path. The bridge dispatch (`dom_dispatch_event`)
// already sets/restores `window.event` around its listener invocation.
// Inline handlers compiled by `collect_and_compile_event_handlers` take no
// `event` parameter, so the only way for handler bodies like
// `onclick="alert(event.type)"` to see the event is through this global.
// `js_set_window_event_for_legacy` returns the prior value (so the caller
// can restore it after invoking the handler).
// ============================================================================
extern "C" Item js_set_window_event_for_legacy(Item event) {
    Item global = dom_realm_global();
    Item event_key = js_name_item("event");
    Item prev = dom_realm_get(global, event_key);
    dom_realm_set(global, event_key, event);
    return prev;
}

extern "C" void js_restore_window_event_for_legacy(Item prev) {
    Item global = dom_realm_global();
    dom_realm_set_name(global, "event", prev);
}

// ============================================================================
// Event Dispatch (3-phase propagation)
// ============================================================================

// build propagation path from target to root
static constexpr int DOM_EVENT_PATH_LIMIT = 128;
// Only closed-tree flags are exposed to composedPath().
static constexpr uint8_t DOM_EVENT_IN_SHADOW_TREE = 1 << 2;

static int build_path(Item target, const char* type, bool composed, void** path, bool* path_is_dom,
    uint8_t* flags, int max_path) {
    int count = 0;
    void* key = get_event_target_key(target);
    // load has no Document-to-Window parent, including capture and synthetic bubbling.
    const bool document_has_window_parent = strcmp(type, "load") != 0;

    // Non-element document/window targets use the same canonical keys as
    // addEventListener(), so dispatchEvent() finds listeners registered on
    // document/window even when the JS object is a proxy/wrapper.
    if (key == (void*)&_document_sentinel) {
        if (count < max_path) { path_is_dom[count] = false; path[count++] = (void*)&_document_sentinel; }
        if (document_has_window_parent && count < max_path) { path_is_dom[count] = false; path[count++] = (void*)&_window_sentinel; }
        return count;
    }
    if (key == (void*)&_window_sentinel) {
        if (count < max_path) { path_is_dom[count] = false; path[count++] = (void*)&_window_sentinel; }
        return count;
    }

    // start from target's DOM node
    void* node_ptr = dom_unwrap_element(target);
    if (!node_ptr) {
        // plain JS-object EventTarget
        path_is_dom[count] = false;
        path[count++] = key;
        return count;
    }

    DomNode* node = (DomNode*)node_ptr;
    DomDocument* doc = dom_node_ancestor_document(node);
    const bool has_shadow = doc && doc->js.has_shadow_roots;
    DomElement* original_shadow = has_shadow ? dom_shadow_root(node) : nullptr;

    // walk from target up to root
    bool reached_document = false;
    uint8_t slot_flag = 0;
    DomNode* current = node;
    while (current && count < max_path) {
        DomElement* element = current->as_element();
        const ShadowStyle* state = has_shadow && element ? element->shadow_style() : nullptr;
        DomElement* host = state ? state->host.get() : nullptr;
        flags[count] = slot_flag | (host && state->closed ? DOM_EVENT_PATH_CLOSED_ROOT : 0);
        if (has_shadow && dom_shadow_root(current)) flags[count] |= DOM_EVENT_IN_SHADOW_TREE;
        slot_flag = 0;
        path_is_dom[count] = true;
        path[count++] = (void*)current;
        if (doc && current == doc->root) {
            reached_document = true;
            break;
        }
        if (host) {
            // Non-composed events stop at their original shadow root. An intervening
            // shadow tree entered through an assigned slot still leads to its host.
            if (!composed && current == original_shadow) break;
            current = host;
            continue;
        }
        if (DomElement* slot = has_shadow ? dom_find_assigned_slot(current) : nullptr) {
            DomElement* root = dom_shadow_root(slot);
            if (root && root->is_closed_shadow_root()) slot_flag = DOM_EVENT_PATH_CLOSED_SLOT;
            current = slot;
        } else current = dom_source_parent(current);
    }

    // add document and window sentinels at the end (root of propagation)
    if (reached_document && count < max_path) { path_is_dom[count] = false; path[count++] = (void*)&_document_sentinel; }
    if (reached_document && document_has_window_parent && count < max_path) { path_is_dom[count] = false; path[count++] = (void*)&_window_sentinel; }

    return count;
}

class DomEventPathPins {
public:
    explicit DomEventPathPins(DomDocument* document) : document_(document) {}
    ~DomEventPathPins() {
        for (int i = 0; i < count_; i++) dom_node_unpin(document_, refs_[i], DOM_NODE_PIN_EVENT_QUEUE);
    }
    void add(DomNode* node) {
        if (!document_ || !node) return;
        DomNodeRef ref = dom_node_ref(node);
        if (dom_node_pin(document_, ref, DOM_NODE_PIN_EVENT_QUEUE)) refs_[count_++] = ref;
    }
private:
    DomDocument* document_;
    DomNodeRef refs_[DOM_EVENT_PATH_LIMIT];
    int count_ = 0;
};

DomNode* dom_retarget_node(DomNode* target, DomElement* shadow, DomNode* against) {
    while (shadow && !dom_shadow_including_contains(shadow, against)) {
        target = shadow->shadow_host_element();
        shadow = dom_shadow_root(target);
    }
    return target;
}

// wrap a path key back into an Item for currentTarget
static Item wrap_path_key(void* key, bool key_is_dom) {
    if (key == (void*)&_window_sentinel) {
        // window currentTarget is globalThis (the window object).
        return dom_realm_global();
    }
    if (key == (void*)&_document_sentinel) {
        return js_get_document_object_value();
    }
    // Plain JS-object EventTarget: key is a container pointer (Map/Object/VMap).
    // Test this before treating the key as a DomNode: dom_wrap_element
    // dereferences its input as a node, and generic EventTarget maps are not
    // layout nodes despite sharing this listener-key path.
    if (key && !key_is_dom) {
        Item it; it.item = 0; it.container = (Container*)key;
        TypeId tid = get_type_id(it);
        if (tid == LMD_TYPE_MAP || tid == LMD_TYPE_VMAP) {
            return it;
        }
    }
    Item dom = dom_wrap_element(key);
    if (dom.item != 0 && get_type_id(dom) != LMD_TYPE_NULL) return dom;
    return ItemNull;
}

// A path entry as the record stores it. The sentinels are this file's, so the
// mapping to a kind lives here; the module projects a kind back to an Item on
// read (radiant_dom_event_key_to_item), which is the same distinction
// wrap_path_key draws when a script needs the Item now.
static RadiantEvtKey path_key_of(void* key, bool key_is_dom) {
    RadiantEvtKey k = { RADIANT_EVT_KEY_NONE, nullptr };
    if (key == (void*)&_window_sentinel) { k.kind = RADIANT_EVT_KEY_WINDOW; return k; }
    if (key == (void*)&_document_sentinel) { k.kind = RADIANT_EVT_KEY_DOCUMENT; return k; }
    if (!key) return k;
    if (!key_is_dom) {
        Item it; it.item = 0; it.container = (Container*)key;
        TypeId tid = get_type_id(it);
        if (tid == LMD_TYPE_MAP || tid == LMD_TYPE_VMAP) {
            k.kind = RADIANT_EVT_KEY_CONTAINER; k.ptr = key; return k;
        }
    }
    k.kind = RADIANT_EVT_KEY_NODE; k.ptr = key;
    return k;
}

// fire listeners on a specific node for a given phase. `reported_phase`, if
// non-zero, overrides the eventPhase value visible to listeners (used at the
// target node so capture-then-bubble sub-passes both report AT_TARGET).
static void set_event_dispatch_position(void* key, bool key_is_dom, Item event,
                                        int phase, int reported_phase = 0) {
    int visible_phase = reported_phase ? reported_phase : phase;
    // One native write: currentTarget and eventPhase both live in the record.
    dom_event_host_set_position_key(event, path_key_of(key, key_is_dom), visible_phase);
}

static void fire_listeners(void* key, const char* type, Item event, int phase,
                           bool key_is_dom, int reported_phase = 0) {
    RootFrame roots(6);
    Rooted<Item> event_root(roots, event);
    Rooted<Item> callback_root(roots, ItemNull);
    Rooted<Item> this_root(roots, ItemNull);
    Rooted<Item> result_root(roots, ItemNull);
    Rooted<Item> err_root(roots, ItemNull);
    Rooted<Item> signal_root(roots, ItemNull);
    NodeListeners* nl = find_listeners(key);
    if (!nl || nl->count == 0) return;

    set_event_dispatch_position(key, key_is_dom, event_root.get(), phase,
                                reported_phase);

    // Check stop-immediate flag against per-event slot.
    #define _STOP_IMM event_flag_get(event_root.get(), "__stop_imm")

    // Build a value snapshot: addEventListener() can grow and reallocate the
    // listener array during dispatch, so snapshots must not point into it.
    uint64_t* snap = nl && nl->count > 0
        ? (uint64_t*)alloca(sizeof(uint64_t) * nl->count)
        : nullptr;
    int snap_count = 0;
    for (int i = 0; nl && i < nl->count; i++) {
        EventListener* el = &nl->items[i];
        if (el->removed) continue;
        if (strcmp(el->type, type) != 0) continue;
        if (el->is_idl_handler && phase == 1) continue;
        // phase filter — capturing fires only capture listeners; bubbling only
        // non-capture; AT_TARGET fires both.
        if (phase == 1 && !el->capture) continue;
        if (phase == 3 && el->capture) continue;
        snap[snap_count++] = el->order;
    }

    for (int i = 0; i < snap_count; i++) {
        if (_STOP_IMM || js_execution_interrupt_pending()) break;
        NodeListeners* live_nl = find_listeners(key);
        EventListener* live = nl_find_snapshot_listener(live_nl, snap[i]);
        // re-check tombstone in case a prior listener removed this one
        if (!live) continue;
        signal_root.set(event_listener_root_item(live->signal_root));
        bool aborted = signal_is_aborted(signal_root.get());
        // signal getters can mutate registration too; no listener-array pointer crosses script.
        live = nl_find_snapshot_listener(find_listeners(key), snap[i]);
        if (!live) continue;
        if (aborted) { tombstone_listener(live); continue; }

        bool is_idl_handler = live->is_idl_handler;
        bool passive = live->passive;

        // Resolve callback — function or {handleEvent}. `wrap_path_key` can
        // allocate a DOM wrapper, so root the stored listener before it can
        // compact and invalidate a local callback Item.
        callback_root.set(event_listener_root_item(live->callback_root));
        // remove once entries before handleEvent lookup can reenter or grow the listener array.
        if (live->once) tombstone_listener(live);
        this_root.set(wrap_path_key(key, key_is_dom));
        if (!is_idl_handler && !dom_realm_is_callable(callback_root.get())) {
            // EventListener WebIDL: if value is an object, call handleEvent on it
            Item he = dom_realm_get_name(callback_root.get(), "handleEvent");
            if (!dom_realm_is_callable(he)) continue;
            // per spec, `this` is the EventListener object itself
            this_root.set(callback_root.get());
            callback_root.set(he);
        }

        // Set passive flag on the event so preventDefault no-ops within this
        // listener (per HTML spec, passive listeners cannot cancel).
        bool was_passive = event_flag_get(event_root.get(), "__in_passive");
        event_set_bool(event_root.get(), "__in_passive", passive);

        // call the callback with event as argument; isolate exceptions per spec
        Item args[1] = { event_root.get() };
        // Callback allocation can collect the unhandled error lane before the
        // native dispatcher reports it, so retain its return in this frame.
        result_root.set(dom_realm_call_into(callback_root.get(), this_root.get(),
            args, 1, result_root.home()));
        if (js_execution_interrupt_pending()) {
            // host termination unwinds dispatch; ordinary listener exceptions remain isolated (D7.4.3).
            event_set_bool(event_root.get(), "__in_passive", was_passive);
            break;
        }
        if (item_is_error(result_root.get())) {
            err_root.set(js_error_lane_payload(result_root.get()));
            log_event_exception_detail(is_idl_handler
                ? "event handler" : "event listener", type, err_root.get());
            report_exception_to_window_onerror(err_root.get(), type);
        } else if (is_idl_handler &&
                   get_type_id(result_root.get()) == LMD_TYPE_BOOL &&
                   !it2b(result_root.get())) {
            dom_event_host_prevent_default(event_root.get());
        }

        // restore previous passive context
        event_set_bool(event_root.get(), "__in_passive", was_passive);
    }

    #undef _STOP_IMM
}

Item dom_dispatch_event(Item elem_item, Item event_item) {
    JS_RETURN_IF_ERROR(js_execution_interrupt_status());
    RootFrame roots(5);
    Rooted<Item> elem_root(roots, elem_item);
    Rooted<Item> event_root(roots, event_item);
    Rooted<Item> global_root(roots, ItemNull);
    Rooted<Item> previous_global_event_root(roots, ItemNull);
    Rooted<Item> related_target_root(roots, ItemNull);
    elem_item = elem_root.get();
    event_item = event_root.get();
    if (!dom_event_runtime_state_ensure()) return (Item){.item = ITEM_FALSE};
    // Per spec: dispatchEvent(null) / dispatchEvent(non-Event) throws TypeError.
    TypeId evt_tid = get_type_id(event_item);
    if (event_item.item == 0 || evt_tid == LMD_TYPE_NULL ||
        evt_tid == LMD_TYPE_UNDEFINED) {
        Item n = js_name_item("TypeError");
        Item m = js_name_item(
            "Failed to execute 'dispatchEvent' on 'EventTarget': "
            "parameter 1 is not of type 'Event'.");
        return dom_raise(n, m);
    }
    // get event type
    Item type_val = event_get_item(event_item, "type");
    const char* type = fn_to_cstr(type_val);
    if (!type) {
        log_error("dom_dispatch_event: event has no type");
        return (Item){.item = ITEM_FALSE};
    }

    // F19/ES25: direct DOM dispatch enters the same native scope as trusted
    // input. The re-entry guard keeps the shared propagation walk below as the
    // single engine for both paths instead of creating a JS-only default tier.
    if (dom_event_host_is(event_item) &&
        !dom_event_host_synthetic_dispatch_is_reentry(event_item) &&
        dom_unwrap_element(elem_item)) {
        Item unified_result = dom_event_host_dispatch_synthetic(elem_item,
                                                                    event_item);
        if (unified_result.item != ITEM_NULL) return unified_result;
    }

    // get bubbles flag
    Item bubbles_val = event_get_item(event_item, "bubbles");
    bool bubbles = js_is_truthy(bubbles_val);

    // Spec: throw InvalidStateError DOMException if event is already being dispatched.
    if (event_flag_get(event_item, "__dispatch_flag")) {
        Item n = js_name_item("InvalidStateError");
        Item m = js_name_item(
            "Failed to execute 'dispatchEvent' on 'EventTarget': "
            "The event is already being dispatched.");
        return dom_raise(n, m);
    }

    // Mark event as dispatching.
    event_set_bool(event_item, "__dispatch_flag", true);

    // unwrapping also returns text/comment nodes; the SMIL seam accepts only elements.
    DomNode* target_node = (DomNode*)dom_unwrap_element(elem_root.get());
    if (DomElement* target = target_node ? target_node->as_element() : nullptr) {
        double detail = 0;
        item_try_to_double(event_get_item(event_root.get(), "detail"), &detail);
        dom_engine_svg_timing_event(target, type, bubbles, detail);
        if (js_is_truthy(event_get_item(event_root.get(), "isTrusted"))) {
            double x, y;
            if (item_try_to_double(event_get_item(event_root.get(), "clientX"), &x) &&
                item_try_to_double(event_get_item(event_root.get(), "clientY"), &y)) {
                dom_svg_dispatch_use_timing_event(target, (float)x, (float)y, type, bubbles, detail);
            }
        }
        // accessKey timing observes user character input independently of the focused element.
        if (strcmp(type, "keydown") == 0 && js_is_truthy(event_get_item(event_root.get(), "isTrusted"))) {
            RootFrame key_roots(1);
            Rooted<Item> key_root(key_roots, event_get_item(event_root.get(), "key"));
            dom_engine_svg_timing_key(target, fn_to_cstr(key_root.get()));
        }
    }

    // Per DOM spec, the propagation flags (stop, stop-immediate, canceled)
    // are NOT reset at the start of dispatch. They persist whether set
    // before-dispatch (legacy: stopPropagation()/preventDefault() called
    // before dispatchEvent) or by a previous re-dispatch.

    // build propagation path (target → ... → document → window)
    void* path[DOM_EVENT_PATH_LIMIT];
    bool path_is_dom[DOM_EVENT_PATH_LIMIT] = {};
    uint8_t path_flags[DOM_EVENT_PATH_LIMIT] = {};
    // DOM node ids can numerically equal Lambda TypeIds, so carry origin
    // metadata with each path entry instead of reinterpreting a DomNode pointer
    // as a generic EventTarget container during bubbling.
    bool composed = js_is_truthy(event_get_item(event_item, "composed"));
    int path_len = build_path(elem_item, type, composed, path, path_is_dom, path_flags, DOM_EVENT_PATH_LIMIT);
    related_target_root.set(event_get_item(event_item, "relatedTarget"));
    DomNode* related = (DomNode*)dom_unwrap_element(related_target_root.get());
    DomElement* related_shadow = dom_shadow_root(related);

    // A related node inside the dispatcher can retarget to the dispatcher itself.
    if (path_len == 0 || (related != target_node &&
        dom_retarget_node(related, related_shadow, target_node) == target_node)) {
        dom_event_host_clear_path(event_item);
        event_set_bool(event_item, "__dispatch_flag", false);
        return (Item){.item = b2it(!event_flag_get(event_item, "__default_prevented"))};
    }

    // Store the exact path before invoking listeners: DOM mutations during
    // dispatch must not rewrite composedPath(), and generic targets/window
    // cannot be reconstructed from a DOM parent chain. It is stored as native
    // keys and projected to Items only when composedPath() is called.
    DomEventPathEntry entries[DOM_EVENT_PATH_LIMIT];
    DomNode* retargeted[DOM_EVENT_PATH_LIMIT];
    DomNode* related_path[DOM_EVENT_PATH_LIMIT];
    DomNode* adjusted_target = target_node;
    DomDocument* doc = target_node ? dom_node_ancestor_document(target_node) : nullptr;
    DomElement* target_shadow = doc && doc->js.has_shadow_roots ? dom_shadow_root(target_node) : nullptr;
    DomEventPathPins path_pins(doc);
    DomEventPathPins related_pins(dom_node_ancestor_document(related));
    bool clear_targets = false;
    for (int i = 0; i < path_len; i++) {
        DomNode* participant = path_is_dom[i] ? (DomNode*)path[i] : nullptr;
        DomNode* adjusted_related = dom_retarget_node(related, related_shadow, participant);
        DomNode* visible = dom_retarget_node(adjusted_target, target_shadow, participant);
        // Crossing a host with indistinguishable targets cannot expose the transition.
        if (visible != adjusted_target && participant && participant == adjusted_related) {
            path_len = i;
            break;
        }
        if (visible != adjusted_target) {
            adjusted_target = visible;
            target_shadow = dom_shadow_root(visible);
        }
        if (i == 0 || (participant && participant == adjusted_target)) {
            clear_targets = target_shadow || dom_shadow_root(adjusted_related);
        }
        entries[i] = {path_key_of(path[i], path_is_dom[i]), path_flags[i]};
        path_pins.add(participant);
        related_pins.add(adjusted_related);
        retargeted[i] = adjusted_target;
        related_path[i] = adjusted_related;
    }
    dom_event_host_set_path(event_item, entries, path_len);

    // The initial target is native, so Lambda dispatch can do this without a JS realm.
    dom_event_host_set_target(event_item, elem_root.get());
    DomNode* visible_target = target_node;
    DomNode* visible_related = related;

    // Shadow listeners retain the enclosing global event. This decision uses
    // the original invocation path even when listeners move its participants.
    Item event_key = js_name_item("event");
    bool publish_global_event = dom_realm_active();
    if (publish_global_event) {
        global_root.set(dom_realm_global());
        previous_global_event_root.set(dom_realm_get(global_root.get(), event_key));
    }
    bool global_event_visible = false;
    auto set_visible_targets = [&](int index) {
        if (visible_target != retargeted[index]) {
            visible_target = retargeted[index];
            dom_event_host_set_target(event_item, dom_wrap_element(visible_target));
        }
        if (visible_related != related_path[index]) {
            visible_related = related_path[index];
            event_set_item(event_item, "relatedTarget", dom_wrap_element(visible_related));
        }
    };
    auto prepare_invocation = [&](int index) {
        set_visible_targets(index);
        bool visible = (path_flags[index] & DOM_EVENT_IN_SHADOW_TREE) == 0;
        if (publish_global_event && visible != global_event_visible) {
            dom_realm_set(global_root.get(), event_key,
                visible ? event_root.get() : previous_global_event_root.get());
            global_event_visible = visible;
        }
    };

    #define _STOP_PROP (js_execution_interrupt_pending() || event_flag_get(event_item, "__stop_prop"))
    #define _STOP_IMM (js_execution_interrupt_pending() || event_flag_get(event_item, "__stop_imm"))
    // F18: masks are captured once for this cascade. A miss means the
    // corresponding store cannot contribute at any path node this dispatch.
    bool js_live = dom_event_type_has_js_listeners(type);
    bool author_live = dom_engine_author_template_event_live(type);
    bool author_cascade = author_live &&
        dom_event_host_author_template_dispatch_begin(event_item);
    if (!author_cascade) author_live = false;

    // path[0] = target, path[1] = parent, ... path[n-1] = window
    // Phase 1: Capture — from root down to target (exclusive)
    for (int i = path_len - 1; i > 0; i--) {
        if (_STOP_PROP) break;
        if (js_live) {
            prepare_invocation(i);
            int at_boundary = retargeted[i] && path[i] == retargeted[i] ? 2 : 0;
            fire_listeners(path[i], type, event_item, 1, path_is_dom[i], at_boundary);
        }
    }

    // Phase 2: Target — per spec, capture-listeners run first then bubble
    // listeners, both reported with eventPhase = AT_TARGET (2). A plain stop
    // still permits peers on this node; only immediate stop suppresses them.
    bool target_reached = !_STOP_PROP;
    if (target_reached) {
        prepare_invocation(0);
        if (js_live) {
            fire_listeners(path[0], type, event_item, 1, path_is_dom[0], 2);
        }
    }
    if (target_reached && !_STOP_IMM) {
        if (js_live) {
            fire_listeners(path[0], type, event_item, 3, path_is_dom[0], 2);
        }
    }
    if (target_reached && author_live && path_is_dom[0] && !_STOP_IMM) {
        set_event_dispatch_position(path[0], path_is_dom[0], event_item, 3, 2);
        dom_engine_dispatch_author_template_participant(path[0], event_item, type);
    }

    // Phase 3: Bubble — from target parent up to root
    for (int i = 1; i < path_len; i++) {
        if (_STOP_PROP) break;
        int at_boundary = retargeted[i] && path[i] == retargeted[i] ? 2 : 0;
        if (!bubbles && !at_boundary) continue;
        if (js_live || author_live) prepare_invocation(i);
        if (js_live) {
            fire_listeners(path[i], type, event_item, 3, path_is_dom[i], at_boundary);
        }
        if (author_live && path_is_dom[i] && !_STOP_IMM) {
            set_event_dispatch_position(path[i], path_is_dom[i], event_item, 3, at_boundary);
            dom_engine_dispatch_author_template_participant(path[i], event_item, type);
        }
    }

    if (clear_targets) {
        dom_event_host_set_target(event_item, ItemNull);
        if (related) event_set_item(event_item, "relatedTarget", ItemNull);
    } else set_visible_targets(path_len - 1);

    if (author_cascade) dom_event_host_author_template_dispatch_end(event_item);
    #undef _STOP_IMM
    #undef _STOP_PROP

    // set eventPhase to NONE after dispatch
    event_set_int(event_item, "eventPhase", 0);

    // currentTarget is reset to null after dispatch (per spec).
    dom_event_host_clear_lambda_dispatch_position(event_item);

    // Per DOM spec §2.10 step 26: at the end of dispatch, unset stop
    // propagation flag, stop immediate propagation flag, and dispatch flag.
    // (canceled / defaultPrevented flag PERSISTS across dispatches.)
    event_set_bool(event_item, "__stop_prop", false);
    event_set_bool(event_item, "__stop_imm", false);
    event_set_bool(event_item, "cancelBubble", false);

    // Clear dispatching flag.
    event_set_bool(event_item, "__dispatch_flag", false);
    dom_event_host_clear_path(event_item);

    // Restore the previous `window.event` value (legacy IE-style).
    if (publish_global_event) {
        dom_realm_set(global_root.get(), event_key, previous_global_event_root.get());
    }

    // Compact tombstoned listeners now that dispatch is done. Walk all
    // touched nodes in the path.
    for (int i = 0; i < path_len; i++) {
        NodeListeners* nl = find_listeners(path[i]);
        if (nl) nl_compact(nl);
    }

    bool prevented = event_flag_get(event_item, "__default_prevented");
    if (prevented) {
        event_set_bool(event_item, "defaultPrevented", true);
        event_set_bool(event_item, "returnValue", false);
    }

    log_debug("dom_dispatch_event: dispatched '%s' on %p (prevented=%d)",
              type, (void*)path[0], (int)prevented);

    // dispatchEvent returns false only when the event is cancelable AND
    // preventDefault was called.
    JS_RETURN_IF_ERROR(js_execution_interrupt_status());
    Item cancelable = event_get_item(event_item, "cancelable");
    bool ret_false = prevented && js_is_truthy(cancelable);
    return (Item){.item = ret_false ? ITEM_FALSE : ITEM_TRUE};
}

// ============================================================================
// Lifecycle
// ============================================================================

static void event_listener_entry_release(NodeListenerEntry* entry) {
    NodeListeners* nl = &entry->listeners;
    for (int j = 0; j < nl->count; j++) {
        if (!nl->items[j].removed) note_listener_type(nl->items[j].type, -1);
        if (nl->items[j].type) mem_free(nl->items[j].type);
        event_listener_release_roots(&nl->items[j]);
    }
    if (nl->items) mem_free(nl->items);
    if (entry->owner_doc && entry->node_ref.address) {
        dom_node_unpin(entry->owner_doc, entry->node_ref, DOM_NODE_PIN_EVENT_QUEUE);
    }
    if (entry->target_root) {
        heap_unregister_gc_root(entry->target_root);
        mem_free(entry->target_root);
    }
    *entry = {};
}

void dom_events_trace_gc_target(void* key, gc_heap* gc) {
    if (!dom_event_runtime_state_get()) return;
    NodeListeners* listeners = find_listeners(key);
    if (!listeners) return;
    for (int i = 0; i < listeners->count; i++) {
        EventListener* listener = &listeners->items[i];
        if (!listener->gc_owner || listener->removed) continue;
        if (listener->callback_root) gc_mark_item(gc, *listener->callback_root);
        if (listener->signal_root) gc_mark_item(gc, *listener->signal_root);
    }
}

bool dom_events_target_has_listener(void* key, const char* type) {
    if (!dom_event_runtime_state_get()) return false;
    NodeListeners* listeners = find_listeners(key);
    if (listeners) for (int i = 0; i < listeners->count; i++) {
        EventListener* listener = &listeners->items[i];
        if (!listener->removed && strcmp(listener->type, type) == 0) return true;
    }
    return false;
}

void dom_events_forget_gc_target(void* key) {
    if (!dom_event_runtime_state_get()) return;
    int slot = find_listener_entry_slot(key);
    if (slot < 0) return;
    EventTargetIndexEntry lookup = {key, slot};
    if (_entry_index) EventTargetIndexMap::erase(_entry_index, lookup);
    event_listener_entry_release(&_entries[slot]);
}

void dom_events_release_document(DomDocument* document) {
    if (!document || !dom_event_runtime_state_get()) return;
    for (int i = 0; i < _entry_count; i++) {
        if (_entries[i].owner_doc == document)
            dom_events_forget_gc_target(_entries[i].key);
    }
}

void dom_events_reset(void) {
    if (!dom_event_runtime_state_get()) return;
    for (int i = 0; i < _entry_count; i++) event_listener_entry_release(&_entries[i]);
    if (_entries) {
        mem_free(_entries);
        _entries = nullptr;
    }
    _entry_count = 0;
    _entry_capacity = 0;
    if (_entry_index) {
        EventTargetIndexMap::destroy(_entry_index);
        _entry_index = nullptr;
    }
    if (_type_counts) {
        EventTypeCountMap::destroy(_type_counts);
        _type_counts = nullptr;
    }
    _event_registration_order = 0;
}

#undef dom_event_rt_state
#undef _entries
#undef _entry_count
#undef _entry_capacity
#undef _entry_index
#undef _type_counts
#undef _event_registration_order

static void dom_event_capsule_destroy(void* capsule) {
    JsDomEventRuntimeState* state = (JsDomEventRuntimeState*)capsule;
    // js_runtime_state_release_heap_resources() resets listener roots before
    // heap destruction; only the empty context-local capsule remains here.
    if (state->entries || state->entry_index) {
        log_error("js-dom-events: context destroyed before listener roots were released");
    }
    mem_free(state);
}
