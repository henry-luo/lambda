/**
 * dom_events.h — DOM Event System for Lambda JS Runtime
 *
 * Implements addEventListener/removeEventListener/dispatchEvent on DOM nodes
 * with 3-phase event propagation (capture → target → bubble).
 *
 * Event listeners are stored in an external hash map keyed by DomNode pointer,
 * avoiding modifications to the DomNode struct.
 */
#pragma once

struct DomNode;
struct DomElement;
DomNode* dom_retarget_node(DomNode* target, DomElement* shadow, DomNode* against);

#ifdef __cplusplus
extern "C" {
#endif

#include "lambda/lambda.h"

// ============================================================================
// Event Listener Management
// ============================================================================

/** Conservative per-realm interest index, including EventTarget IDL handlers. */
bool dom_event_type_has_js_listeners(const char* type);

/**
 * addEventListener(elem, type, callback, capture)
 * @param elem_item   Wrapped DOM element or document proxy
 * @param type_item   String: event type (e.g., "click", "load")
 * @param cb_item     Function: listener callback
 * @param opts_item   Boolean (useCapture) or options object {capture, once, passive}
 * @return ItemNull on success, or a thrown error from options conversion.
 */
Item dom_add_event_listener(Item elem_item, Item type_item, Item cb_item, Item opts_item);

/**
 * removeEventListener(elem, type, callback, capture)
 */
void dom_remove_event_listener(Item elem_item, Item type_item, Item cb_item, Item opts_item);

/**
 * Record assignment to an EventTarget `on<type>` IDL property. Event handler
 * attributes occupy a listener-list slot, so dispatch must merge them with
 * addEventListener registrations in assignment order.
 */
void dom_event_handler_property_set(Item target, const char* property_name,
                                       int property_name_len, Item value);

/** Record an inline handler while a native DOM wrapper is being initialized. */
void dom_event_handler_property_set_for_node(void* dom_node,
                                                const char* property_name,
                                                int property_name_len,
                                                Item value);
Item dom_event_handler_for_node(void* dom_node, const char* event_type);

/**
 * dispatchEvent(elem, event) → bool
 * Dispatches event through capture → target → bubble phases.
 * @param elem_item   Target element
 * @param event_item  Event object (Map with type, bubbles, cancelable, etc.)
 * @return Boolean Item (true if not preventDefault'd)
 */
Item dom_dispatch_event(Item elem_item, Item event_item);
// host resource completion dispatches a non-bubbling, non-cancelable element event.
Item dom_dispatch_resource_event(void* element, const char* type);

// ============================================================================
// Event Object Creation
// ============================================================================

/**
 * Create an Event object.
 * @param type     String: event type
 * @param bubbles  bool: whether the event bubbles (default: false)
 * @param cancelable bool: whether the event is cancelable (default: false)
 * @return Event object (Map with type, bubbles, cancelable, target, etc.)
 */
Item js_create_event(const char* type, bool bubbles, bool cancelable);

// Browser-generated plain events retain the native trust bit through dispatch.
Item js_create_native_event(const char* type, bool bubbles, bool cancelable);

/**
 * Create an Event with full EventInit (composed flag set explicitly).
 */
Item js_create_event_init(const char* type, bool bubbles, bool cancelable, bool composed);

/**
 * Create a legacy TextEvent object for document.createEvent("TextEvent").
 * TextEvent is obsolete but still used by older editing tests.
 */
Item js_create_text_event_init(const char* type, bool bubbles, bool cancelable,
                               bool composed, Item view, const char* data);

/**
 * Build a synthetic click MouseEvent for HTMLElement.prototype.click().
 * Composed=true, bubbles=true, cancelable=true, detail=1; all coordinate/
 * button/modifier fields default to 0/false per the HTML spec.
 */
Item js_create_click_mouse_event(void);

/**
 * Create a CustomEvent with full EventInit (composed flag) plus detail.
 */
Item js_create_custom_event_init(const char* type, bool bubbles, bool cancelable,
                                 bool composed, Item detail);

// ============================================================================
// Generic EventTarget — a plain JS object that can be used as an event target
// ============================================================================

/**
 * Construct a fresh EventTarget. The returned object has addEventListener,
 * removeEventListener, and dispatchEvent methods bound such that this-receiver
 * is the storage key.
 */
Item js_create_event_target(void);
void js_event_target_install_methods(Item target);

// ============================================================================
// Event subclass constructors (called by JsCtor wrappers in js_globals.cpp).
// Each takes (type, init) and returns an Event-shaped object stamped with the
// extra IDL members and typed class identity for instanceof.
// ============================================================================
Item js_ctor_ui_event_fn(Item type, Item init);
Item js_ctor_focus_event_fn(Item type, Item init);
Item js_ctor_mouse_event_fn(Item type, Item init);
Item js_ctor_wheel_event_fn(Item type, Item init);
Item js_ctor_keyboard_event_fn(Item type, Item init);
Item js_ctor_composition_event_fn(Item type, Item init);
Item js_ctor_input_event_fn(Item type, Item init);
Item js_ctor_pointer_event_fn(Item type, Item init);
Item js_ctor_touch_event_fn(Item type, Item init);
Item js_ctor_transition_event_fn(Item type, Item init);
Item js_ctor_animation_event_fn(Item type, Item init);
Item js_ctor_webgl_context_event_fn(Item type, Item init);
Item js_ctor_message_event_fn(Item type, Item init);
void js_message_event_install_prototype(Item prototype);
Item js_ctor_storage_event_fn(Item type, Item init);
void js_storage_event_install_prototype(Item prototype);
Item js_ctor_submit_event_fn(Item type, Item init);
Item js_ctor_form_data_event_fn(Item type, Item init);
void js_form_event_install_prototype(Item prototype, bool form_data);
Item js_create_native_form_data_event(Item form_data);
Item dom_dispatch_form_submit_event(Item form, Item submitter);
Item js_ctor_toggle_event_fn(Item type, Item init);
void js_toggle_event_install_prototype(Item prototype);
Item js_ctor_progress_event_fn(Item type, Item init);
void js_progress_event_install_prototype(Item prototype);
Item js_create_native_progress_event(const char* type, double loaded, double total);
Item js_ctor_command_event_fn(Item type, Item init);
void js_command_event_install_prototype(Item prototype);
Item js_create_native_command_event(Item command, Item source);
Item js_create_native_toggle_event(const char* type, bool old_open, bool new_open,
                                   bool cancelable, Item source);
Item js_ctor_security_policy_violation_event(Item type, Item init);
void js_security_policy_violation_event_install_prototype(Item prototype);
Item js_ctor_content_visibility_auto_state_change_event(Item type, Item init);
void js_content_visibility_event_install_prototype(Item prototype);
Item js_create_native_content_visibility_event(bool skipped);
Item js_create_message_event(const char* type, Item data, Item source, Item origin);
void dom_install_event_payload_getters(Item prototype, const char* const* fields,
    size_t count, Item (*getter)(Item, Item, Item*, int, uint64_t*));
Item js_ctor_static_range_fn(Item init);

// ============================================================================
// Native event factories (Radiant input bridge — §7 of Radiant_Design_Event.md).
// Each builds a spec-compliant Event object with isTrusted = true and
// bubbles = true so it propagates through the JS dispatcher just like a
// scripted user event. Caller passes pre-decoded modifier booleans to keep
// dom_events independent of radiant/event.hpp's RDT_MOD_* layout.
// ============================================================================
Item js_create_native_mouse_event(const char* type,
    double client_x, double client_y,
    int button, int buttons,
    bool ctrl, bool shift, bool alt, bool meta,
    int detail, Item related_target);

/** Override the timestamp for deterministic native-event simulation. */
void js_event_set_timestamp(Item event, double timestamp_ms);
void dom_event_set_movement(Item event, double movement_x, double movement_y);
void dom_event_set_offset(Item event, double offset_x, double offset_y);

/** PE6 (Radiant_Design_Paint_Engine.md): the W3C pen axes of a native PointerEvent. */
typedef struct DomPointerAxes {
    double pressure, tangential_pressure;
    double tilt_x, tilt_y, twist;   // degrees; W3C rounds them to integers
} DomPointerAxes;

/** A null `axes` gives a mouse's values: pressure 0.5 while a button is down, else 0. */
Item js_create_native_pointer_event(const char* type,
    double client_x, double client_y,
    int button, int buttons,
    bool ctrl, bool shift, bool alt, bool meta,
    const char* pointer_type, int pointer_id, bool is_primary,
    const DomPointerAxes* axes);

/** PE6: one sample a native pointer event coalesces, `age` seconds before the event. */
typedef struct DomPointerSample {
    float x, y, pressure, tilt_x, tilt_y, twist;
    double age;
} DomPointerSample;

/** Attach the samples a native pointer event coalesces, oldest first, for dom.pointer_samples. */
void dom_event_set_pointer_samples(Item event, const DomPointerSample* samples, int count);

// Native touch events carry a one-contact snapshot for host-driven gestures.
// `is_active` selects whether the contact remains in touches/targetTouches.
Item js_create_native_touch_event(const char* type,
                                  double client_x, double client_y,
                                  bool ctrl, bool shift, bool alt, bool meta,
                                  bool is_active, bool cancelable);

Item js_create_native_css_event(const char* type, const char* detail_name,
    const char* detail_value, double elapsed_time);
Item js_create_native_svg_time_event(const char* type, double detail, double seconds);
Item js_create_time_event_init(const char* type, double detail, Item view);

Item js_create_native_keyboard_event(const char* type,
    const char* key, const char* code,
    int legacy_key_code,
    bool ctrl, bool shift, bool alt, bool meta,
    bool repeat);

Item js_create_native_focus_event(const char* type, Item related_target);

Item js_create_native_composition_event(const char* type,
    const char* data);

Item js_create_native_wheel_event(const char* type,
                                  double client_x, double client_y,
                                  double delta_x, double delta_y,
                                  int buttons,
                                  bool ctrl, bool shift, bool alt, bool meta,
                                  bool cancelable);

// Physical wheel/touch input is cancelable while an active non-passive listener
// on its propagation path can prevent the default action.
bool dom_input_event_cancelable(void* target_node, const char* type);

// Stage 4C Phase B: native DragEvent factory. DragEvent extends MouseEvent
// (same clientX/clientY/button geometry) plus a `dataTransfer`. `type` is one
// of dragstart/dragenter/dragover/dragleave/drop/dragend. The `data_transfer`
// is the single session DataTransfer shared across the whole gesture so
// setData() in dragstart is visible to getData() in drop (browser-faithful).
Item js_create_native_drag_event(const char* type,
    double client_x, double client_y, Item data_transfer,
    bool ctrl, bool shift, bool alt, bool meta);

// Radiant_Design_Editable.md §13: native InputEvent factory.
// `type` is "beforeinput" or "input"; the former is cancelable, the latter is
// not (Input Events Level 2 §3.2). `data_transfer` may be ItemNull.
// `target_ranges` is a JS array of StaticRange-shaped objects (each with
// startContainer/startOffset/endContainer/endOffset/collapsed) that the
// returned event exposes via `getTargetRanges()`. Pass ItemNull or an empty
// array if no ranges apply (e.g. historyUndo/Redo).
Item js_create_native_input_event(const char* type,
    const char* input_type, const char* data,
    bool is_composing, Item data_transfer, Item target_ranges);

/**
 * §7.4.6 (U-7) — IE-style `window.event` set/restore helpers for any
 * non-EventTarget native dispatch site. Use around a direct compiled
 * handler invocation:
 *   Item prev = js_set_window_event_for_legacy(event);
 *   handler_fn();
 *   js_restore_window_event_for_legacy(prev);
 * The bridge dispatch (`dom_dispatch_event`) sets `window.event`
 * itself, including inline attributes installed as IDL handlers.
 */
Item js_set_window_event_for_legacy(Item event);
void js_restore_window_event_for_legacy(Item prev);

// ============================================================================
// Lifecycle
// ============================================================================

/**
 * Reset event system state. Call between documents in batch mode.
 */
void dom_events_reset(void);
struct DomDocument;
// release native pins and listener roots before the document registry retires.
void dom_events_release_document(struct DomDocument* document);
// GC-owned native targets trace listener slots instead of globally rooting them.
void dom_events_trace_gc_target(void* key, struct gc_heap* gc);
bool dom_events_target_has_listener(void* key, const char* type);
void dom_events_forget_gc_target(void* key);

// ============================================================================
// Host-facing entry points (F23) — see the note in dom.h
// ============================================================================

/** Form-control role predicates consulted by the UA activation stage. */
bool dom_is_submit_button(void* dom_elem);
bool dom_is_reset_button(void* dom_elem);

/** requestSubmit() bridge shared by the native and script activation paths. */
Item dom_form_request_submit_bridge(Item form_item, Item submitter_item);

#ifdef __cplusplus
struct DomElement;
struct JsRuntimeState;

/** Resolve a control's form owner, honouring an explicit `form=` association. */
DomElement* dom_find_form_owner(void* control);

#endif

#ifdef __cplusplus
}
#endif
