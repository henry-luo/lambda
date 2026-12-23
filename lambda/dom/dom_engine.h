#pragma once

// Engine-provided operations the DOM core needs (ES40 provider seams).
//
// `lambda/dom/` is compiled into lambda-rt, whose declared dependencies do not
// include radiant; radiant depends on lambda-rt, not the reverse. So the core
// cannot call an engine function by its own name -- it declares one here, ships
// a weak default in dom_engine_seam.cpp, and the engine supplies the strong
// definition. A runtime linked without an engine still links, and answers
// absence rather than failing.
//
// This is the same shape as dom_engine_load_document_native and the ~66
// DOM_F_ENGINE catalog rows; these eighteen were reaching radiant directly.
// Only calls that traffic in *native* types belong here. An engine call that
// traffics in script values is the DOM calling the script runtime, which is a
// different API and does not exist yet.
//
// Residual: three signatures still name radiant types by pointer, forward
// declared below, and two call sites still need radiant's enum and pseudo-state
// constants. That is a compile-time dependency, not a link-time one, so the
// seam does its job; removing the includes is separate work.

#include "../lambda-data.hpp"
#include <stddef.h>
#include "lib/layout_boxes.h"
#include "lib/dom_image.h"
#include "lib/font/css_font_load.h"

struct DomDocument;
struct DomElement;
struct DocState;
struct UiContext;
struct RadiantHistoryTraversal;
struct RadiantInputValidity;

#ifdef __cplusplus
extern "C" {
#endif

// author templates: whether an event name has live author-template participants,
// and the per-node participation callback
bool dom_engine_author_template_event_live(const char* event_name);
void dom_engine_dispatch_author_template_participant(void* dom_node, Item event,
                                                     const char* event_name);

// per-document engine state, wrapper cache, editing commands
DocState* dom_engine_document_ensure_state(DomDocument* document, const char* owner);
void dom_engine_reset_wrapper_cache(void);
bool dom_engine_exec_command(void* document, const char* command, const char* value);

CssFontLoad* dom_engine_css_font_load_begin(DomDocument* document, const char* font, size_t font_len,
    const char* text, size_t text_len, CssFontLoadStatus* status);
CssFontLoadStatus dom_engine_css_font_load_poll(DomDocument* document, CssFontLoad* request);
bool dom_engine_css_font_load_check(const CssFontLoad* request);
bool dom_engine_css_font_load_face(const CssFontLoad* request, size_t index, CssFontLoadFaceInfo* result);
void dom_engine_css_font_load_destroy(CssFontLoad* request);

// session history (browsing-context state, owned by the shell)
bool dom_engine_history_initialize(DomDocument* document);
int dom_engine_history_length(DomDocument* document);
const char* dom_engine_history_scroll_restoration(DomDocument* document);
bool dom_engine_history_go(DomDocument* document, int delta,
                           RadiantHistoryTraversal* traversal);
bool dom_engine_history_set_location(DomDocument* document, const char* url_text,
                                     RadiantHistoryTraversal* traversal);

// a form control's live value: interaction state, not DOM state
int dom_engine_input_value_kind(const char* type);
const char* dom_engine_input_live_value(DomElement* element);
bool dom_engine_input_set_live_value(DomElement* element, const char* value);
void dom_engine_input_reset_live_value(DomElement* element);
bool dom_engine_input_value_sanitize(const char* type, const char* value,
                                     char* output, size_t output_size);
bool dom_engine_input_value_as_number(const char* type, const char* value,
                                      double* output);
void dom_engine_input_value_validate(const char* type, const char* value,
                                     const char* min_value, const char* max_value,
                                     const char* step_value,
                                     RadiantInputValidity* output);

// Is an event cascade in flight? The engine's descriptor dispatch continues the
// cascade it is called from and fails closed outside one, so this is what lets
// dispatch pick the implementation that is correct for where it was called
// rather than answering false at the top level (ESO109).
bool dom_engine_event_cascade_active(void);

// view tree: commit pending mutations, resolve a native hit target, report an
// active layout, or refresh a pseudo-class flag
void dom_engine_reconcile_dom_mutations(UiContext* uicon, DomDocument* doc);
void* dom_engine_element_from_point(DomDocument* doc, float x, float y);
void* dom_engine_subtree_element_from_point(DomElement* root, float x, float y);
bool dom_engine_hit_test_skips_subtree(DomElement* element);
bool dom_engine_content_hidden_for_user_agent(DomElement* element);
bool dom_engine_content_is_skipped(DomElement* element, bool include_self);
// owned UTF-8 text, or null when no rendered view is available; caller uses mem_free.
char* dom_engine_element_inner_text(DomElement* element);
void dom_engine_svg_timing_event(DomElement* target, const char* type, bool bubbles, double detail);
void dom_engine_svg_timing_key(DomElement* target, const char* key);
bool dom_engine_layout_active(DomDocument* doc);
// synchronize scroll-dependent offsets without committing pending DOM layout.
void dom_engine_resolve_scrolled_geometry(DomDocument* doc);

// committed layout coordinates only; absence leaves zero outputs and never forces layout.
bool dom_engine_element_viewport_origin(DomElement* element, float* x, float* y);
bool dom_engine_attribute_has_relational_css_dependency(DomDocument* document, const char* name);
bool dom_engine_attribute_has_css_dependency(DomDocument* document, DomElement* element, const char* name);
bool dom_engine_inline_style_has_css_dependency(DomDocument* document, DomElement* element,
    const char* old_value);
bool dom_engine_inner_paint_attribute(DomElement* element, const char* name);
void dom_engine_publish_inner_paint_attribute_write(DomElement* element, const char* attribute, bool changed);
void dom_engine_publish_metadata_change(DomDocument* document);
void dom_engine_sync_pseudo_state(void* view, uint32_t pseudo_flag, bool set);

// selected native pointer stream: 0/1 success, -1 inactive ID, -2 detached target.
int dom_engine_pointer_capture(DomElement* element,int32_t pointer_id,unsigned operation);

void dom_engine_install_animation_globals(void);
void dom_engine_animation_frame_prepare(void* document, double timestamp_ms, bool preserve_css_time);

// one-shot named frame events; the document owns requests, never script closures
uint64_t dom_engine_frame_request(void* owner, const char* event_name);
uint64_t dom_engine_frame_request_once(void* owner, const char* event_name);
bool dom_engine_window_watch(void* owner, const char* event_name, bool enabled);
bool dom_engine_history_traverse_native(void* owner, int delta);
uint64_t dom_engine_window_event_watermark(DomDocument* doc);
void dom_engine_window_event_subscribers(DomDocument* doc, const char* event_name, Item event, uint64_t watermark);
bool dom_engine_frame_cancel(void* owner, uint64_t token);
bool dom_engine_frame_tick(DomDocument* document, double timestamp_ms);
bool dom_engine_window_is_closed(void* ui_context);

#ifdef __cplusplus
}
#endif
