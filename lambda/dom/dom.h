/**
 * JavaScript DOM API Bridge for Lambda
 *
 * Wraps Lambda's Element data model and Radiant's DomElement layer
 * to expose standard DOM manipulation APIs from JavaScript.
 *
 * Wrapping strategy:
 *   Radiant DOM nodes are branded native VMaps owned by the radiant bridge.
 *   Document and foreign-document proxies are branded native VMaps as well.
 *
 * All functions use extern "C" for MIR JIT compatibility.
 */
#pragma once

#include "lambda/input/css/dom_xml_serializer.h"
#include "lib/strview.h"

#ifdef __cplusplus
extern "C" {
#endif

bool dom_element_is_svg(void* element);
bool dom_svg_is_text(void* element);
const char* dom_element_namespace_uri(void* element);
const char* dom_element_lookup_namespace_uri(void* element, const char* prefix);
const char* dom_element_attribute_ns(void* element, const char* namespace_uri, const char* local_name);
void dom_invalidate_layout_subtree(void* node);
void dom_svg_invalidate_presentation(void* node);



#include "lambda/lambda.h"

StrView dom_item_text_view(Item item);

// =============================================================================
// DOM Context Management
// =============================================================================

/**
 * Set the current DomDocument for JS execution.
 * Must be called before executing JS code that accesses the DOM.
 * @param dom_doc  DomDocument* (void* for C linkage compatibility)
 */
void dom_set_document(void* dom_doc);

/**
 * Get the current DomDocument.
 * @return DomDocument* cast to void*, or NULL if no document is set
 */
void* dom_get_document(void);

// reports whether the active browsing context accepts cookie changes.
bool dom_cookies_enabled(void);

// Queue the iframe's load event after its navigated document is ready.
void dom_iframe_navigation_complete(void* iframe);
void dom_dispatch_pending_resource_loads();
void dom_queue_resource_completion(void* element, bool loaded);
void dom_queue_image_completion(void* image, bool loaded);

/**
 * Set the current Radiant UiContext for JS DOM layout/geometry queries.
 * The pointer is borrowed from the active JS document session.
 */
void dom_set_ui_context(void* ui_context);

/**
 * Get the current Radiant UiContext.
 */
void* dom_get_ui_context(void);

// Records whether the active document Runtime is owned by a host frame loop.
// This setting is context-local and must be applied after binding that Runtime.
void dom_set_host_driven_loop(bool enabled);
bool dom_is_host_driven_loop(void);

// Live NamedNodeMap VArray over the element's native attribute storage.
Item dom_attribute_collection_bridge(void* elem);

// DOMRect-shaped object: x/y/top/left/right/bottom/width/height as doubles,
// on interned keys. dom.cpp, dom_observers.cpp and dom_selection.cpp
// each built this themselves.
Item dom_make_rect(double x, double y, double width, double height);
// Same rect, told which document owns it. Inside a realm the two are identical;
// with no realm this one can still build the fields, out of the document's own
// Input rather than the JS object model (ESO81). This header is included from
// C, so it is an overload rather than a defaulted argument.
Item dom_make_rect_in(struct DomDocument* doc,
                      double x, double y, double width, double height);

/**
 * Return whether the document has a committed geometry snapshot.
 * This predicate never performs style resolution or layout.
 */
bool dom_has_committed_geometry_snapshot(void* dom_doc);
bool dom_ensure_geometry_snapshot(struct DomDocument* dom_doc);
bool dom_property_reads_box_geometry(const char* name);
float dom_scrollable_extent(void* element, bool width_axis);
float dom_svg_geometry_fallback_dimension(void* element, bool width_axis);

/**
 * Return the topmost painted SVG element at viewport coordinates, or NULL.
 * Native pointer dispatch uses this alongside regular CSS-box hit testing so
 * SVG descendants retain their geometric event target even though they do not
 * each own a CSS layout box.
 */
void* dom_document_svg_element_from_point(void* dom_doc, float x, float y);
void* dom_svg_element_from_point(void* element, float x, float y);
void dom_svg_dispatch_use_timing_event(void* element, float x, float y, const char* type, bool bubbles, double detail);
// geometry bounds in the element's local SVG user coordinate system.
bool dom_svg_element_geometry_bounds(void* element, float* left, float* top,
    float* right, float* bottom);
// SVG2 conditional processing uses user preferences; requiredFeatures is obsolete and ignored.
bool dom_svg_conditions_match(const char* extensions, const char* languages, const char* preferences);
bool dom_svg_element_is_eligible(void* element);
void* dom_svg_switch_selected_child(void* element);
const char* dom_document_preferred_languages(void* document);
bool dom_document_set_preferred_languages(void* document, const char* languages);
// shared SVG positioning rectangle for HTML layout, paint and geometry.
bool dom_svg_foreign_object_rectangle(void* element, float* x, float* y, float* width, float* height);
bool dom_svg_foreign_object_clips(void* element);
// six affine coefficients map the CSS containing rectangle to viewport coordinates.
bool dom_svg_foreign_object_client_transform(void* element, float matrix[6]);
bool dom_svg_foreign_object_local_point(void* element, float x, float y, float* local_x, float* local_y);

/**
 * Viewport bounds of an element drawn by an <svg> (not the outer <svg>, nor
 * HTML inside <foreignObject>): such an element has no CSS box, so its bounds
 * are its SVG bounding box transformed as it is painted (CSSOM View §6.1).
 * False, leaving the outputs untouched, for any other element.
 */
bool dom_svg_element_client_bounds(void* dom_elem, float* x, float* y,
                                   float* width, float* height);

/**
 * Return the exact native target used by document.elementFromPoint() without
 * allocating a JavaScript wrapper. Automation assertions use this bridge so
 * their result cannot diverge from the public DOM API.
 */
void* dom_document_element_from_point_native(void* dom_doc, float x, float y);

// Commits a pending transient-document reflow at the script/event-loop
// checkpoint. Long-lived Radiant sessions keep ownership of their frame loop.
bool dom_commit_headless_layout(void);

/** Advance the active document's CSS animation scheduler by one headless frame. */
bool dom_tick_headless_animation_frame(void);
// advance CSS animations by a measured delta instead of one nominal 1/60 s step
bool dom_tick_headless_animation_frame_advance(double delta_seconds);

/** Commit pending DOM mutations at a one-shot headless rendering checkpoint. */
bool dom_commit_headless_layout_checkpoint(void);

// Lazy DomElement* with tag "#document" used so JS Range/Selection APIs can
// accept `document` (or a foreign-doc wrapper) as a node container.
void* dom_get_or_create_doc_node(void* dom_doc);

/**
 * Focus a contenteditable host through the shared DOM Selection state without
 * constructing a JavaScript return value. Used by native automation for
 * Lambda template documents, which do not own a JS runtime.
 */
bool dom_focus_editing_host_for_automation(void* dom_elem);

// =============================================================================
// Named Element Access on Window
// =============================================================================

/**
 * Register all elements with 'id' attributes as properties on the global object.
 * Implements browser-like named access on the Window object.
 * @param root  DomElement* root of the DOM tree (void* for C linkage in header)
 */
struct DomElement;
#ifdef __cplusplus
void dom_register_named_elements(DomElement* root);
DomElement* dom_find_element_by_id(DomElement* root, const char* id);
#endif

/** Resolve and activate a popover target from a button activation. */
void* dom_popover_target_for_button(void* button);
int dom_popover_target_action(void* button);
bool dom_activate_popover(void* popover, int action, void* source);
void dom_popover_pointer_event(void* document, void* target, const char* type, int32_t pointer_id);

// =============================================================================
// DOM Wrapping / Unwrapping
// =============================================================================

/**
 * Wrap a DomElement* into a Lambda Item (Map with DOM type marker).
 * @param dom_elem  DomElement* (void* for C linkage)
 * @return Item wrapping the element, or ITEM_NULL if dom_elem is NULL
 */
Item dom_wrap_element(void* dom_elem);

/** Return whether an item is a wrapped HTML canvas element. */
bool dom_is_html_canvas_element(Item item);

// Insert through the Mark-aware DOM mutation path. Native clients that create
// detached DOM nodes must use these bridges so the view tree and the backing
// Lambda Element stay in lockstep (D6.3.3).
Item dom_append_child_bridge(void* parent, Item child);
// Internal parser staging updates both trees without publishing a script mutation.
bool dom_parser_move_child(void* parent, void* child);
void dom_clear_script_reactions(struct DomDocument* document);
Item dom_remove_child_bridge(void* parent, Item child);
bool dom_remove_backed_child(struct DomElement* parent, struct DomNode* child);
Item dom_insert_before_bridge(void* parent, Item new_child, Item reference_child);

// Create a detached element with a real Mark backing. Editing and bridge
// clients must not use a synthetic layout-only element for persisted DOM work.
void* dom_create_backed_element_bridge(void* document, const char* tag);
Item dom_parse_contextual_fragment(Item start, Item markup);
void* dom_create_backed_element_ns_bridge(void* document, const char* tag, const char* namespace_uri);
// Document behind a node wrapper or the document proxy (ESO93). Returns DomDocument*.
void* dom_document_from_item(Item item);

// Clone a Document into an independently owned DOM tree, with optional descendants.
Item dom_clone_document_bridge(Item document_item, Item deep_arg);
Item dom_import_node_bridge(void* document, void* element, bool deep);

// The script runner changes this only for the dynamic extent of a classic
// script evaluation. Returns the previous element for nested evaluations.
void* dom_document_swap_current_script(void* document, void* script_element);

// Acquiring a document needs the engine's loader, which lives in the radiant
// target above this one, so loading is split at the seam: the engine parses and
// answers a DomDocument*, and the core wraps it as a node. Splitting it this way
// keeps the engine half free of any dependency on module *initialisation* --
// `import dom` alone must work, and the module's host API is only bound when
// `radiant` is imported (ESO80).
void* dom_engine_load_document_native(const char* path);
bool dom_retain_owned_document(void* document);

// Bind the engine module's host API if it is not bound already. `import dom`
// must stand on its own, but every engine-side wrapper call goes through that
// pointer, and it is only set when `radiant` is imported -- so importing dom
// alone used to load a document and then crash wrapping it. The dom module
// calls this at init; without an engine linked the weak default does nothing.
void dom_engine_bind_host(const void* host_api);

/**
 * Unwrap a Lambda Item to get the DomElement*.
 * @param item  Item previously returned by dom_wrap_element
 * @return DomElement* or NULL if item is not a DOM node
 */
void* dom_unwrap_element(Item item);

/**
 * Return an <option>'s live selectedness, including IDL writes to .selected.
 * This is distinct from the immutable selected content attribute.
 */
bool dom_option_selectedness(void* dom_elem);

/**
 * Create a selector matcher configured for a DOM document's live UI state.
 * The opaque return value is a SelectorMatcher* for Radiant's native bridge,
 * allocated in `pool` (a Pool*, normally a SelectorQueryScratch pool).
 */
void* dom_create_selector_matcher_bridge(void* dom_doc, void* pool);

/** Return the identity-preserving Document proxy that owns a DOM node. */
Item dom_owner_document_for_node(void* node);

/**
 * Check if an Item is a wrapped DOM node.
 * @param item  Item to test
 * @return true if item is a wrapped DomElement
 */
bool dom_is_node(Item item);
bool dom_is_element(Item item);

/**
 * Check if an Item is a document proxy object.
 * @param item  Item to test
 * @return true if item is the document proxy
 */

/**
 * Get the document proxy object for bare 'document' identifier resolution.
 * Returns a singleton Map-based proxy whose callable properties are installed
 * as direct targets under D7.2.2; dynamic data properties use the getter.
 * @return Document proxy Item
 */
Item js_get_document_object_value(void);

/**
 * Resolve dynamic property access on the document proxy.
 */
Item dom_document_proxy_get_property(Item prop_name);

/**
 * Dispatch property set on document proxy.
 */
Item dom_document_proxy_set_property(Item prop_name, Item value);

// =============================================================================
// Foreign documents & document.implementation
// =============================================================================

/** Returns DomDocument* if `item` is a foreign-doc wrapper, else null. */
void* dom_get_foreign_doc(Item item);

/** Returns true if `item` is the document.implementation singleton. */
bool dom_is_implementation(Item item);

/** Get (lazily creating) the document.implementation singleton. */
Item dom_get_implementation(void);

/** Build a foreign HTML document (used by createHTMLDocument). */
Item js_create_foreign_html_doc(const char* title);

/** Build a foreign XML/empty document (used by createDocument). */
Item js_create_foreign_xml_doc(const char* qualified_name);

/** Build a DocumentType node stub (used by createDocumentType). */
Item dom_create_doctype_node(const char* name, const char* public_id, const char* system_id);

/** Save the current active document and switch to `new_doc`. Returns the prior doc. */
void* dom_swap_active_document(void* new_doc);
void  dom_restore_active_document(void* prev_doc);

// =============================================================================
// Document Method Dispatcher
// =============================================================================

/**
 * Dispatch document.property access.
 * Supported properties: body, documentElement, head, title
 * @param prop_name String Item with property name
 * @return Property value as Item
 */
Item dom_document_get_property(Item prop_name);

// =============================================================================
// Element Property Access (DOM-aware)
// =============================================================================

/**
 * Install a compiled event handler function into the DOM element's IDL
 * handler slot, e.g. "onclick". This is used for initial HTML attributes
 * after they are compiled by the document script runner.
 */
bool dom_set_event_handler_function(void* dom_elem, const char* attr_name, Item fn);

/**
 * Set a CSS inline style property on a DOM element.
 * Converts camelCase JS property names to CSS hyphenated form.
 * E.g., "fontFamily" → "font-family", "display" → "display"
 * @param elem       Wrapped DOM element Item
 * @param prop_name  String Item with JS-style property name
 * @param value      String Item with CSS value
 * @return The value that was set, or ITEM_NULL on failure
 */
Item dom_set_style_property(Item elem, Item prop_name, Item value);
Item dom_get_style_property(Item elem, Item prop_name);

// =============================================================================
// Computed Style (window.getComputedStyle)
// =============================================================================

/**
 * Get computed style object for a DOM element.
 * Returns a wrapper object whose properties resolve to computed CSS values.
 * @param elem   Wrapped DOM element Item
 * @param pseudo String Item for pseudo-element ("before", "after") or null
 * @return Computed style wrapper Item
 */
Item dom_get_computed_style(Item elem, Item pseudo);

/**
 * Get a computed CSS property value from a computed style wrapper.
 * @param style_item  Computed style wrapper from dom_get_computed_style
 * @param prop_name   String Item with CSS property name (camelCase or hyphenated)
 * @return String Item with the computed CSS value
 */
Item dom_computed_style_get_property(Item style_item, Item prop_name);

/**
 * Check if an Item is a computed style wrapper object.
 * @param item  Item to test
 * @return true if item wraps a computed style
 */
bool dom_is_computed_style_item(Item item);
bool dom_is_inline_style_item(Item item);

// =============================================================================
// classList API (v12)
// =============================================================================

/**
 * Get a classList property.
 * Supported: length, value
 * @param elem       Wrapped DOM element Item
 * @param prop_name  String Item with property name
 * @return Property value as Item
 */
Item dom_classlist_get_property(Item elem, Item prop_name);

// =============================================================================
// dataset API (v12)
// =============================================================================

/**
 * Get a dataset property (camelCase → data-kebab-case attribute).
 * @param elem       Wrapped DOM element Item
 * @param prop_name  String Item with camelCase property name
 * @return String value or undefined
 */
Item dom_dataset_get_property(Item elem, Item prop_name);

/**
 * Set a dataset property (camelCase → data-kebab-case attribute).
 * @param elem       Wrapped DOM element Item
 * @param prop_name  String Item with camelCase property name
 * @param value      String value to set
 * @return The value that was set
 */
Item dom_dataset_set_property(Item elem, Item prop_name, Item value);

// =============================================================================
// location API (v12)
// =============================================================================

/**
 * Get a location/URL property.
 * Supported: href, protocol, hostname, port, pathname, search, hash, host, origin
 * @param prop_name  String Item with property name
 * @return String value
 */
Item dom_location_get_property(Item prop_name);
size_t dom_location_component_count(void);
const char* dom_location_component_name(size_t index);
Item dom_location_get_component(Item document, size_t index);
Item dom_location_set_component(Item document, size_t index, Item value);

// =============================================================================
// Node.contains() (v12)
// =============================================================================

/**
 * Check if a node contains another node (or is the same node).
 * @param elem   Wrapped DOM element (parent)
 * @param other  Wrapped DOM element (potential descendant)
 * @return Boolean Item
 */
Item dom_contains(Item elem, Item other);

/**
 * Compare two wrapped DOM nodes using the DOM structural-equality algorithm.
 * @return Boolean Item
 */
Item dom_is_equal_node(Item node, Item other);
Item dom_is_same_node(Item node, Item other);

// =============================================================================
// style.setProperty() / style.removeProperty() (v12b)
// =============================================================================

/**
 * Dispatch style method calls: setProperty, removeProperty.
 * @param elem        Wrapped DOM element Item
 * @param method_name String Item with method name
 * @param args        Array of argument Items
 * @param argc        Argument count
 * @return Result Item
 */

// =============================================================================
// Host-facing entry points (F23)
//
// The Radiant engine, the Lambda runtime and the JS runtime all drive these.
// They are declared here instead of being re-declared `extern "C"` at each call
// site, because a prototype copied per caller is how a signature drifts from
// its definition without the linker noticing. Jube modules reach the same core
// through JubeHostDomAPI (ES34), never through this header.
// =============================================================================

/** Session/runtime teardown. */
void dom_shutdown(void);
void dom_batch_reset(void);
void dom_collections_release_context(void);

// Wrap a materialized creation-time membership list as an immutable NodeList
// VArray. The backend precisely traces the retained list (D6.2.1/D9.5.5).
Item dom_static_node_list_from_array(Item items);
Item dom_static_radio_node_list_from_array(Item items);
Item dom_static_rect_list_from_array(Item items);
// Static DOM collection views share the same precisely traced backend; the
// caller supplies the declared Jube collection brand.
Item dom_static_collection_from_array(Item items, const void* host_type);
void dom_foreign_documents_release_context(void);

/** Element-state queries used by the native event and form paths. */
bool dom_is_disabled(void* dom_elem);
bool dom_is_connected(void* dom_elem);

/** Construct a File with its Blob bytes and File prototype for DOM consumers. */
Item js_file_new(Item parts, Item name, Item options);

/** Activation bridges invoked after the UA tier claims an event. */
Item dom_focus_method_bridge(void* dom_elem, bool focus);
Item dom_scroll_into_view_bridge(void* dom_elem);
void dom_select_set_selected_index_bridge(void* dom_elem, Item value);

/** dataset expando write, routed from the JS property-set path. */
// -----------------------------------------------------------------------------
// Scheduling seam (F25/ES33)
//
// The DOM core defers work — observer delivery, selectionchange coalescing, the
// iframe load drain — but it does not own the loop that runs it, and naming the
// JS event loop directly would make the core JS-specific for what is really a
// "run this after the current turn settles" request. These two entries are
// implemented by the adapter in lambda/js/, which is where knowledge of the
// loop belongs; the callback Item itself is ordinary runtime value construction
// and stays with the caller.
// -----------------------------------------------------------------------------

/** Run `callback` once the current script's writes settle (microtask turn). */
void dom_schedule_microtask(Item callback);

/** Run `callback` on the next task turn (zero-delay timer). */
void dom_schedule_task(Item callback);

// -----------------------------------------------------------------------------
// Realm-prototype seam (ESO79/ES33)
//
// A DOM value built by the core often has to carry the realm's exposed
// interface prototype, so that `range instanceof Range` and friends hold. That
// lookup -- read <ctor_name> off the realm global, take its `prototype` -- is
// JS object-model knowledge, and it was open-coded identically at eight sites
// across dom.cpp, dom_selection.cpp and dom_cssom.cpp. The core now names what
// it wants; the adapter in lambda/js/ knows where a realm keeps it.
//
// All three answer harmlessly when there is no realm (a Lambda-only document),
// which is what lets these construction paths stay realm-neutral.
// -----------------------------------------------------------------------------

/** The realm's `<ctor_name>` constructor, or ItemNull when absent. */
Item dom_realm_constructor(const char* ctor_name);

/** The realm's `<ctor_name>.prototype`, or ItemNull when absent. */
Item dom_realm_constructor_prototype(const char* ctor_name);

/** A registered autonomous custom element's prototype, or ItemNull. */
Item dom_realm_custom_element_prototype(const char* local_name);
Item dom_realm_custom_element_upgrade(Item element);
Item dom_custom_element_upgrade_candidates(Item root);
void dom_realm_custom_element_connection(Item element, bool connected);
void dom_realm_custom_element_attribute(Item element, const char* name,
    StrView old_value, StrView value);
void dom_custom_element_tree_changed(void* node, bool connected);
void dom_custom_elements_registry_changed(void);
void* dom_form_first_submitter(void* form, bool skip_disabled);
bool dom_css_element_is_default(void* element);
bool dom_css_element_is_indeterminate(void* element);
bool dom_css_element_matches_range(void* element, bool out_of_range);
int dom_css_element_matches_validity(void* element, bool invalid, bool user);
int dom_css_element_placeholder_shown(void* element);
const char* dom_form_control_current_value(struct DomElement* element);
void dom_set_user_validity(void* element, bool value);
void dom_form_mark_user_validity(void* form);

/** Give `value` the realm prototype for `<ctor_name>`; no-op when absent. */
void dom_realm_apply_prototype(Item value, const char* ctor_name);

// The realm's binding table, for the one DOM feature that genuinely writes to
// it: HTML named-property access on Window (`<div id=foo>` reachable as
// `window.foo`). The *policy* -- never clobber a user-assigned global, prefer a
// connected element, refresh a stale detached wrapper -- is HTML semantics and
// stays in the core; only "where does a realm keep its bindings" is the
// adapter's to answer. All three no-op or answer null without a realm.

/** Whether the realm has an own binding named `name`. */
// Is a JS realm bound to this document? The DOM core is realm-neutral (ES33),
// but a few answers only exist inside a realm -- prototype chains above all.
// Core code asks this before reaching for any of them, so a Lambda-only script
// gets absence rather than a crash (ESO81).
bool dom_realm_active(void);

bool dom_realm_has_own(const char* name);

/** The realm's binding for `name`, or ItemNull. */
Item dom_realm_lookup(const char* name);

/** Bind `name` to `value` in the realm. */
void dom_realm_define(const char* name, Item value);

#ifdef __cplusplus
struct DomDocument;
struct JsRuntimeState;
/** Per-runtime-state teardown for the DOM-owned caches. */
/** contenteditable HTML insertion, driven by the editing waist. */
bool dom_exec_insert_html(DomDocument* doc, const char* html);

/** Mutation-sequence reads for incremental reconciliation. */
uint32_t dom_mutation_epoch(DomDocument* doc);
#endif

void dom_schedule_animation_frame(Item callback);

#ifdef __cplusplus
}

struct DomElement;

class DomAttributeOldValue {
public:
    explicit DomAttributeOldValue(const char* value);
    explicit DomAttributeOldValue(StrView value);
    DomAttributeOldValue(DomElement* element, const char* name);
    ~DomAttributeOldValue();
    const char* get() const { return value_; }
    StrView view() const { return {value_, length_}; }
    DomAttributeOldValue(const DomAttributeOldValue&) = delete;
    DomAttributeOldValue& operator=(const DomAttributeOldValue&) = delete;
private:
    char* value_;
    size_t length_;
};
#endif
