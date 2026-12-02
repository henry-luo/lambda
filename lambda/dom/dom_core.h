#pragma once

/**
 * dom_core.h — the catalog's C surface (ES39/ES40).
 *
 * Every function here has the uniform shape `Item f(Item x argc)` the catalog
 * requires, so one declaration in dom_api.def can be expanded into a host-table
 * slot, a Jube `dom.*` registration, a `radiant.*` alias and a JS binding
 * without per-surface adapters. The `dom_core_*` bodies are the irreducible
 * mechanism (section 4); the `dom_fp_*` bodies are native fast paths for
 * derived operations, each answerable to its derivation string (ES43).
 *
 * Nothing here has a second implementation elsewhere: a body either *is* the
 * mechanism or is a two-line delegation to it.
 */

#include "lambda/lambda.h"
#include "dom_broadcast_channel.h"

struct DomDocument;
struct DomElement;

#ifdef __cplusplus
extern "C" {
#endif

// geometry and selection results share the same realm-neutral map builder.
Item dom_result_map(struct DomDocument* doc, const char* const* keys, const Item* vals, int count);
Item dom_make_rect_data(struct DomDocument* doc, double x, double y, double width, double height);

typedef void* (*DomPopoverRebuildMatch)(void* node, void* old_root, void* new_root);
void dom_popover_follow_rebuild(void* document, void* old_root, void* new_root,
                                DomPopoverRebuildMatch match);

// Flags carried by every catalog row (see dom_api.def header).
enum DomOpFlags {
    DOM_F_NEUTRAL  = 1u << 0,
    DOM_F_MUTATES  = 1u << 1,
    DOM_F_SNAPSHOT = 1u << 2,
    DOM_F_ENGINE   = 1u << 3,
    DOM_F_FASTPATH = 1u << 4,
    // No Lambda face yet: the row is in the catalog so the module can reach it,
    // but it is not published to `dom.*`. States the policy explicitly instead
    // of leaving it to the absence of DOM_F_NEUTRAL, which states a property.
    DOM_F_NATIVE   = 1u << 5,
};
#define DOM_NO_BODY nullptr

// --- core: node reads
// Node and tree operation rows (bodies in dom.cpp, beside the bridges they
// call; the ordinal executor's arms delegate to these).
Item dom_core_create_from_markup(Item context, Item markup);
Item dom_core_append_child(Item parent, Item child);
Item dom_core_remove_child_op(Item parent, Item child);
Item dom_core_insert_before_op(Item parent, Item node, Item ref);
Item dom_core_replace_child(Item parent, Item new_node, Item old_node);
Item dom_core_clone_node(Item n, Item deep);
Item dom_core_normalize(Item n);
Item dom_core_has_child_nodes(Item n);
Item dom_core_scroll_into_view_op(Item n);
Item dom_core_scroll_into_view_options_op(Item n, Item options);
Item dom_core_scroll_into_view_if_needed_op(Item n, Item center_if_needed);
Item dom_core_contains_op(Item a, Item b);
Item dom_core_equal_node(Item a, Item b);
Item dom_core_same_node_op(Item a, Item b);
Item dom_core_lookup_namespace_uri(Item n, Item prefix);
Item dom_core_dispatch(Item n, Item event);
Item dom_core_dispatch_op(Item n, Item event);
Item dom_core_pointer_samples(Item event);
Item dom_engine_request_frame(Item n, Item event_name);
Item dom_engine_request_frame_once(Item n, Item event_name);
Item dom_engine_viewport_size(Item n);
Item dom_engine_cancel_frame(Item n, Item token);
Item dom_engine_watch_window(Item n, Item event_name, Item enabled);
Item dom_engine_history_traverse(Item n, Item delta);
Item dom_core_location_hash(Item n);
Item dom_engine_media_info(Item n);
Item dom_engine_media_command(Item n, Item command, Item value);

// CharacterData rows (bodies in dom.cpp, beside the dom_text_*_method calls).
Item dom_core_replace_data(Item n, Item offset, Item count, Item data);
Item dom_core_insert_data(Item n, Item offset, Item data);
Item dom_core_append_data(Item n, Item data);
Item dom_core_delete_data(Item n, Item offset, Item count);
Item dom_core_substring_data(Item n, Item offset, Item count);
Item dom_core_split_text(Item n, Item offset);

Item dom_core_node_type(Item n);
Item dom_core_node_name(Item n);
Item dom_core_node_value(Item n);
Item dom_core_parent_node(Item n);
Item dom_core_first_child(Item n);
Item dom_core_last_child(Item n);
Item dom_core_next_sibling(Item n);
Item dom_core_previous_sibling(Item n);
Item dom_core_owner_document(Item n);
// --- core: attributes
Item dom_core_get_attribute(Item n, Item name);
Item dom_core_get_attribute_node(Item n, Item name);
Item dom_core_get_attribute_node_ns(Item n, Item namespace_uri, Item name);
Item dom_core_set_attribute_node(Item n, Item attribute);
Item dom_core_remove_attribute_node(Item n, Item attribute);
Item dom_core_create_attribute(Item document, Item namespace_uri, Item name, Item namespaced);
Item dom_core_attribute_collection_owner(Item attributes);
Item dom_core_remove_named_attribute(Item n, Item namespace_uri, Item name, Item namespaced);
Item dom_core_set_attribute(Item n, Item name, Item value);
Item dom_core_remove_attribute(Item n, Item name);
Item dom_core_attribute_names(Item n);
// --- core: tree mutation
Item dom_core_create_node(Item doc, Item type, Item name, Item data);
Item dom_core_set_node_value(Item n, Item data);
Item dom_core_tc_set_selection(Item n, Item start, Item end, Item dir);
Item dom_core_tc_replace_range(Item n, Item start, Item end, Item text);
Item dom_core_set_text_content(Item n, Item text);
Item dom_core_set_inner_html(Item n, Item html);
// --- core: match / parse / serialize
Item dom_core_matches(Item n, Item selector);
Item dom_core_parse_fragment(Item context, Item markup);
Item dom_core_serialize(Item n, Item outer);
// --- core: geometry
Item dom_core_bounding_box(Item n);
Item dom_core_client_rects(Item n);
Item dom_core_scroll_state(Item n);
Item dom_core_scroll_metrics(Item n);
Item dom_core_set_scroll_state(Item n, Item x, Item y);
Item dom_core_element_from_point(Item doc, Item x, Item y);
// --- core: range / selection composite reads
Item dom_core_range_boundaries(Item r);
Item dom_core_selection_boundaries(Item s);
// --- core: style
Item dom_core_computed_style(Item n, Item prop);
// --- core: listeners (uniform 4-arg shape over dom_events)

// --- fast paths for derived operations (ES43: each equals its derivation)
Item dom_fp_first_element_child(Item n);
Item dom_fp_last_element_child(Item n);
Item dom_fp_next_element_sibling(Item n);
Item dom_fp_previous_element_sibling(Item n);
Item dom_fp_parent_element(Item n);
Item dom_fp_children(Item n);
Item dom_fp_child_nodes(Item n);
Item dom_fp_root_node(Item n);
Item dom_core_get_root_node(Item n, Item options);
Item dom_core_label_control(Item n);
Item dom_fp_document_element(Item n);
Item dom_fp_remove(Item n);
Item dom_fp_create_element(Item doc, Item tag);
Item dom_fp_create_text_node(Item doc, Item data);
Item dom_fp_text_content(Item n);
Item dom_core_query_selector(Item n, Item selector);
Item dom_core_query_selector_all(Item n, Item selector);
Item dom_core_closest(Item n, Item selector);
Item dom_validity_state_flag(Item state, Item name);
Item dom_core_get_element_by_id(Item n, Item id_item);
Item dom_fp_has_attribute(Item n, Item name);
Item dom_fp_has_attributes(Item n);
Item dom_fp_inner_html(Item n);
Item dom_fp_outer_html(Item n);

// DS1: bodies for the element-operation rows added to dom_api.def. Declared
// here because the catalog expansion is what needs to see them.
Item dom_core_toggle_attribute(Item n, Item name, Item force);
Item dom_core_set_attribute_ns(Item n, Item ns, Item qname, Item value);
Item dom_core_get_attribute_ns(Item n, Item ns, Item local);
Item dom_core_has_attribute_ns(Item n, Item ns, Item local);
Item dom_core_remove_attribute_ns(Item n, Item ns, Item local);
Item dom_core_elements_by_tag_name(Item n, Item name);
Item dom_core_elements_by_class_name(Item n, Item name);
Item dom_core_has_child_nodes(Item n);
Item dom_core_normalize(Item n);
Item dom_core_insert_adjacent_element(Item n, Item where, Item node);
Item dom_core_insert_adjacent_html(Item n, Item where, Item html);
Item dom_core_insert_adjacent_text(Item n, Item where, Item text);
Item dom_core_remove_node(Item n, Item index);
Item dom_core_attach_shadow(Item n, Item init);
Item dom_core_activate_button_command(Item receiver);
Item dom_core_compare_document_position(Item a, Item b);
Item dom_core_boundary_from_point(Item n, Item x, Item y, Item behavior);
Item dom_core_text_control_boundary_from_point(Item n, Item x, Item y);
Item dom_core_focus(Item n, Item options);
Item dom_core_blur(Item n);
Item dom_core_show_popover(Item n);
Item dom_core_show_popover_options(Item n, Item options);
Item dom_core_hide_popover(Item n);
Item dom_core_toggle_popover(Item n, Item options);
Item dom_core_show_modal(Item n);
Item dom_core_show_dialog(Item n);
Item dom_core_close_dialog(Item n, Item value);
Item dom_core_request_close_dialog(Item n, Item value);
Item dom_core_set_custom_validity(Item n, Item message);
Item dom_core_set_selection_range(Item n, Item start, Item end, Item dir);
Item dom_core_set_range_text(Item n, Item replacement, Item start, Item end, Item mode);
Item dom_core_select_named_item(Item n, Item name);
Item dom_core_select_add(Item n, Item item, Item before);
Item dom_core_select_show_picker(Item n);

// --- bodies the catalog references that are defined elsewhere in the core
// (range/selection bindings over radiant/dom_range, CSSOM, DOMParser). They
// are declared here, once, so every expansion of dom_api.def sees them.
Item js_range_set_start(Item self_v, Item node_v, Item offset_v);
Item js_range_set_end(Item self_v, Item node_v, Item offset_v);
Item js_range_collapse(Item self_v, Item to_start_v);
Item js_range_get_collapsed(Item self_v);
Item js_range_select_node(Item self_v, Item node_v);
Item js_range_select_node_contents(Item self_v, Item node_v);
Item js_range_to_string(Item self_v);
Item js_range_delete_contents(Item self_v);
Item js_selection_set_base_and_extent(Item self_v, Item anchor_node_v, Item anchor_off_v,
                                      Item focus_node_v, Item focus_off_v);
Item js_selection_modify(Item self_v, Item alter_v, Item dir_v, Item gran_v);
Item js_selection_collapse(Item self_v, Item node_v, Item offset_v);
Item js_selection_extend(Item self_v, Item node_v, Item offset_v);
Item js_selection_select_all_children(Item self_v, Item node_v);
Item dom_global_get_selection(void);
Item dom_create_range(void);
// engine-provided document loader (seam declared in dom.h, ESO80)
Item dom_engine_load_document(Item path);
bool dom_retain_owned_document(void* document);
Item dom_cached_node_wrapper(void* node);
bool dom_cache_node_wrapper(void* node, void* document, Item wrapper);
void dom_attribute_node_owner_changed(void* node);
void* dom_cached_node_wrapper_document(Item wrapper);
void dom_wrapper_weak_slots_processed(void);
void dom_cssom_invalidate_document(void* document);
void dom_cssom_release_context(void);
void* dom_node_owner_document_bridge(void* node);
void* dom_visible_child(void* element, bool first);
void* dom_visible_sibling(void* node, bool forward);
// engine-provided catalog rows (F32): the host implements these, the core
// declares them, and a runtime without an engine gets the weak default.
Item dom_engine_get_state(Item n, Item name);
Item dom_engine_set_state(Item n, Item name, Item value);
Item dom_engine_request_change(Item n);
Item dom_engine_focused(Item n);
Item dom_engine_focus_set(Item n, Item from_keyboard);
Item dom_engine_mouse_focus(Item n);
Item dom_engine_activate_popover(Item a);
Item dom_engine_caret_operation(Item a, Item b, Item c);
Item dom_engine_pointer_selection(Item a, Item b);
Item dom_engine_compose(Item a, Item b, Item c, Item d);
Item dom_engine_ime_status(Item a);
Item dom_engine_edit_sync_selection(Item a, Item b);
Item dom_engine_ime_session(Item a);
Item dom_engine_set_ime_session(Item a, Item b);
Item dom_engine_ime_popup(Item a, Item b, Item c);
Item dom_engine_set_chinese_ime(Item a, Item b);
Item dom_engine_clear_ime_preedit(Item a);
Item dom_engine_clipboard_text(void);
Item dom_engine_clipboard_read(void);
Item dom_engine_clipboard_copy_event(void);
Item dom_engine_clipboard_write(Item text);
Item dom_engine_edit_selection_text(Item a, Item b);
Item dom_engine_edit_selection_html(Item a, Item b);
Item dom_engine_edit_clipboard_write(Item a, Item b, Item c, Item d);
Item dom_engine_context_menu_target(Item a);
Item dom_engine_edit_insert_at_boundary(Item a, Item b, Item c);
Item dom_engine_edit_insert_break(Item a, Item b);
Item dom_engine_edit_select_host(Item a, Item b);
Item dom_engine_edit_replace_range(Item a, Item b, Item c, Item d);
Item dom_engine_edit_split_block(Item a, Item b, Item c, Item d);
Item dom_engine_key_intent(Item a, Item b);
Item dom_engine_navigation_destination(Item a, Item b, Item c);
Item dom_engine_open_context_menu(Item a, Item b);
Item dom_engine_request_navigation(Item a);
Item dom_engine_set_caret(Item a, Item b, Item c);
Item dom_engine_set_ime_preedit(Item a, Item b, Item c);
Item dom_engine_set_password_reveal(Item a, Item b, Item c);
Item dom_engine_tc_value(Item a);
Item dom_engine_ime_preedit(Item a);
Item dom_engine_tc_selection_start(Item a);
Item dom_engine_tc_selection_end(Item a);
Item dom_engine_edit_target(Item a, Item b);
Item dom_engine_edit_node(Item a, Item b);
Item dom_engine_edit_start(Item a, Item b);
Item dom_engine_edit_end(Item a, Item b);
Item dom_engine_edit_start_container(Item a, Item b);
Item dom_engine_edit_end_container(Item a, Item b);
Item dom_engine_edit_epoch(Item a, Item b);
Item dom_engine_edit_begin_transaction(Item a, Item b);
Item dom_engine_edit_abort_transaction(Item a, Item b);
Item dom_engine_edit_retain_delta(Item a, Item b);
Item dom_engine_edit_replay_delta(Item a, Item b, Item c, Item d);
Item dom_engine_edit_release_delta(Item a, Item b);
Item dom_engine_clear_editing_focus(Item a);
Item dom_engine_edit_session(Item a);
Item dom_engine_set_edit_session(Item a, Item b);
Item dom_engine_bind_model_edit_surface(Item a, Item b);
Item dom_engine_finish_model_edit(Item a, Item b);
Item dom_engine_source_drag_position(Item a, Item b, Item c);
Item dom_engine_is_focusable(Item a);
Item dom_engine_dispatch_event(Item n, Item type, Item bubbles, Item cancelable);
Item dom_engine_keyboard_click(Item n);
Item dom_engine_forward_label_click(Item n);
Item dom_engine_keyboard_command(Item n, Item name);
Item dom_engine_caret_surface(Item a);
Item dom_engine_focus_candidates(Item a);
Item dom_engine_check_validity(Item a);
Item dom_engine_close_context_menu(Item a);
Item dom_engine_custom_validity(Item a);
Item dom_engine_dom_delete_dom_range(Item a, Item b);
Item dom_engine_dom_edit_text(Item a, Item b);
Item dom_engine_dom_merge_adjacent_blocks(Item a, Item b, Item c, Item d);
Item dom_engine_dom_insert_html(Item a, Item b, Item c);
Item dom_engine_dom_replace_dom_range(Item a, Item b, Item c);
Item dom_engine_dom_replace_range(Item a, Item b, Item c, Item d, Item e);
Item dom_engine_dom_unwrap_range(Item a, Item b, Item c, Item d, Item e);
Item dom_engine_set_close_guard(Item a, Item b);
Item dom_engine_request_window_close(Item a);
Item dom_engine_set_window_title(Item a, Item b);
Item dom_engine_set_window_min_width(Item a, Item b);
Item dom_engine_dom_wrap_range(Item a, Item b, Item c, Item d, Item e);
Item dom_engine_dropdown_open(Item a);
Item dom_engine_embedded_document_root(Item a);
Item dom_engine_embedding_element(Item a);
Item dom_engine_form_boundary(void);
Item dom_engine_form_entries(Item a, Item b);
Item dom_core_form_close_dialog(Item form, Item submitter);
Item dom_core_form_submit_method(Item form, Item submitter);
const char* dom_form_submission_method(struct DomElement* form, struct DomElement* submitter);
Item dom_form_close_dialog(struct DomElement* form, struct DomElement* submitter);
Item dom_form_submit_entries(struct DomElement* form, struct DomElement* submitter);
Item dom_core_form_submit_entries(Item form, Item submitter);
Item dom_core_form_prepare_submit(Item form, Item submitter);
Item dom_core_form_get_url(Item form, Item submitter, Item entries);
Item dom_core_form_submit_target(Item form, Item submitter);
Item dom_engine_form_url(Item a);
Item dom_engine_hover_index(Item a);
Item dom_engine_option_count(Item a);
Item dom_engine_capture_pointer(Item a);
Item dom_engine_set_canvas_pixels(Item canvas, Item pixels);
Item dom_engine_set_canvas_pixels_rect(Item canvas, Item pixels, Item rect);
Item dom_engine_audio_open(Item a, Item b);
Item dom_engine_audio_capture(Item a, Item b);
Item dom_engine_audio_play(Item a, Item b, Item c);
Item dom_engine_midi_open(Item a, Item b, Item c);
Item dom_engine_midi_command(Item a, Item b, Item c, Item d);
Item dom_engine_midi_info(Item a, Item b);
Item dom_engine_speech_voices(void);
Item dom_engine_speak(Item a, Item b, Item c);
Item dom_engine_speech_command(Item a, Item b, Item c);
Item dom_engine_speech_info(Item a, Item b);
Item dom_engine_audio_clock(Item a);
Item dom_engine_audio_pause(Item a, Item b);
Item dom_engine_audio_close(Item a, Item b);
Item dom_engine_audio_state(Item a, Item b);
Item dom_core_set_pointer_capture(Item a, Item b);
Item dom_core_release_pointer_capture(Item a, Item b);
Item dom_core_has_pointer_capture(Item a, Item b);
Item dom_engine_set_relative_mouse(Item a, Item b);
Item dom_engine_relative_mouse_active(Item a);
Item dom_engine_set_window_fullscreen(Item a, Item b);
Item dom_engine_window_fullscreen(Item a);
Item dom_engine_window_fullscreen_enabled(Item a);
Item dom_engine_query_local_fonts(Item options);
Item dom_engine_input_operation(Item a, Item b);
Item dom_engine_set_range_from_point(Item a, Item b, Item c);
Item dom_engine_range_max(Item a);
Item dom_engine_range_min(Item a);
Item dom_engine_range_value(Item a);
Item dom_engine_reset_form(Item a);
Item dom_engine_scroll_operation(Item a, Item b);
Item dom_engine_selected_index(Item a);
Item dom_engine_set_dropdown_open(Item a, Item b);
Item dom_engine_set_hover_index(Item a, Item b);
Item dom_engine_set_selected_index(Item a, Item b);
Item dom_engine_submit_event(Item a, Item b);
Item dom_engine_value_at_focus(Item a);
Item dom_core_get_property(Item n, Item name);
Item dom_core_set_property(Item n, Item name, Item value);
Item dom_core_invoke(Item n, Item op, Item args);
Item dom_core_css_supports(Item property, Item value);
Item dom_core_css_escape(Item text);
Item dom_core_css_register_property(Item definition);
Item dom_core_css_color_valid(Item value);
Item dom_core_set_data(Item n, Item name, Item value);
Item dom_core_get_data(Item n, Item name);
Item dom_core_drag_set_data(Item event, Item type, Item value);
Item dom_core_drag_set_effect(Item event, Item field, Item value);
Item dom_core_set_event_handler(Item n, Item name, Item handler);
Item dom_parser_parse_from_string(Item markup, Item mime);
Item dom_cssom_stylesheet_get_css_rules(Item sheet_item);
Item dom_cssom_insert_rule(Item sheet_item, Item text_arg, Item index_arg);
Item dom_cssom_delete_rule(Item sheet_item, Item index_arg);

// Lambda has no `undefined`, so absence crossing into a Lambda-facing value is
// null (ESO98, ESO103). This is the *Lambda face's* rule, not the core's: a row
// body may answer `undefined` because JS shares it, and the publication boundary
// in dom_module.cpp is what renders that as null.
Item dom_absent_to_null(Item v);

// Raising from a row body. In a realm this is a JS DOMException-shaped throw,
// as it always was; with no realm there is nothing to throw *into* -- building
// the Error object allocates in the realm's pool -- so the row answers
// ItemError, which is Lambda's error value and what `^` consumes. The name and
// message still reach the log so a Lambda caller's failure is not silent.
Item dom_raise(Item name, Item message);
Item dom_raise_named(const char* name, const char* message);
Item dom_raise_exception(const char* name, const char* message);
Item dom_raise_type_error(const char* message);

// Rows that are literally their JS-facing bridge: the bridge already has the
// row's signature, and its `undefined` becomes null at the publication boundary,
// so one body serves both doors (ES38) instead of a Lambda-only copy.
Item dom_add_event_listener_bridge(Item n, Item type, Item fn, Item opts);
Item dom_create_range_for(Item doc);
Item dom_core_source_range_rects(Item host, Item start, Item end);
Item dom_core_text_node_range_rects(Item host, Item text, Item start, Item end);
Item dom_core_text_control_range_rects(Item n, Item start, Item end);
// CSSOM rows published at ESO114.
Item dom_cssom_rule_get_css_rules(Item);
Item dom_cssom_rule_get_css_text(Item);
Item dom_cssom_rule_get_parent_rule(Item);
Item dom_cssom_rule_get_parent_style_sheet(Item);
Item dom_cssom_rule_get_scope_start(Item);
Item dom_cssom_rule_get_scope_end(Item);
Item dom_cssom_rule_get_property_name(Item);
Item dom_cssom_rule_get_property_syntax(Item);
Item dom_cssom_rule_get_property_inherits(Item);
Item dom_cssom_rule_get_property_initial_value(Item);
Item dom_cssom_rule_get_selector_text(Item);
Item dom_cssom_rule_get_style(Item);
Item dom_cssom_rule_get_type(Item);
Item dom_cssom_rule_get_prototype(Item);
Item dom_cssom_rule_type_prototype(const char*);
Item dom_cssom_rule_get_condition_text(Item);
Item dom_cssom_rule_set_style(Item, Item);
Item dom_cssom_rule_set_css_text(Item, Item);
Item dom_cssom_rule_get_namespace_prefix(Item);
Item dom_cssom_rule_get_namespace_uri(Item);
bool dom_style_camel_to_css_prop(const char* name, char* buffer, size_t size);
Item dom_cssom_rule_decl_get_value(Item, Item);
Item dom_cssom_rule_decl_get_priority(Item, Item);
Item dom_cssom_rule_decl_set_value(Item, Item, Item, Item);
Item dom_cssom_rule_decl_item(Item, Item);
Item dom_cssom_stylesheet_get_disabled(Item);
Item dom_cssom_stylesheet_set_disabled_property(Item, Item);
Item dom_cssom_stylesheet_get_owner_node(Item);
Item dom_cssom_stylesheet_get_owner_rule(Item);
Item dom_cssom_stylesheet_get_parent_style_sheet(Item);
Item dom_cssom_stylesheet_get_href(Item);
Item dom_cssom_stylesheet_get_length(Item);
Item dom_cssom_stylesheet_get_title(Item);
Item dom_cssom_stylesheet_get_type(Item);
Item dom_cssom_get_document_stylesheets_for(Item);
Item dom_cssom_stylesheet_rule_at(Item, Item);
// Bodies of the published range/selection rows (ESO113); a DOM_OP body is
// expanded by the publication trampolines and the arity check, so it must be
// visible wherever dom_api.def is.
Item js_range_clone_contents(Item);
Item dom_range_create_contextual_fragment(Item, Item);
Item js_range_clone_range(Item);
Item js_range_compare_boundary_points(Item, Item, Item);
Item js_range_compare_point(Item, Item, Item);
Item js_range_detach(Item);
Item js_range_extract_contents(Item);
Item js_range_get_bounding_client_rect(Item);
Item js_range_get_client_rects(Item);
Item js_range_get_common_ancestor(Item);
Item js_range_get_end_container(Item);
Item js_range_get_end_offset(Item);
Item js_range_get_start_container(Item);
Item js_range_get_start_offset(Item);
Item js_range_insert_node(Item, Item);
Item js_range_intersects_node(Item, Item);
Item js_range_is_point_in_range(Item, Item, Item);
Item js_range_set_end_after(Item, Item);
Item js_range_set_end_before(Item, Item);
Item js_range_set_start_after(Item, Item);
Item js_range_set_start_before(Item, Item);
Item js_range_surround_contents(Item, Item);
Item js_selection_add_range(Item, Item);
Item js_selection_collapse_to_end(Item);
Item js_selection_collapse_to_start(Item);
Item js_selection_contains_node(Item, Item, Item);
Item js_selection_delete_from_document(Item);
Item js_selection_empty(Item);
Item js_selection_force_direction(Item, Item);
Item js_selection_get_anchor_node(Item);
Item js_selection_get_anchor_offset(Item);
Item js_selection_get_direction(Item);
Item js_selection_get_focus_node(Item);
Item js_selection_get_focus_offset(Item);
Item js_selection_get_is_collapsed(Item);
Item js_selection_get_range_at(Item, Item);
Item js_selection_get_range_count(Item);
Item js_selection_get_type(Item);
Item js_selection_remove_all_ranges(Item);
Item js_selection_remove_range(Item, Item);
Item js_selection_set_position(Item, Item, Item);
Item js_selection_to_string(Item);
Item dom_get_selection_for(Item doc);
Item dom_remove_event_listener_bridge(Item n, Item type, Item fn, Item opts);
Item dom_adopt_node_bridge(Item);
Item dom_style_css_has(Item, Item);
Item dom_get_style_property(Item, Item);
Item dom_set_style_property(Item, Item, Item);
Item dom_presentation_style_set_property(Item, Item, Item);
Item dom_presentation_style_clear(Item);
Item dom_cssom_decl_css_has(Item, Item);
Item dom_cssom_rule_decl_get_property(Item, Item);
Item dom_cssom_rule_decl_set_property(Item, Item, Item);
Item dom_cssom_rule_decl_remove_property(Item, Item);
Item dom_cssom_rule_set_selector_text(Item, Item);
Item dom_document_stylesheets_bridge(void);
Item dom_document_implementation_bridge(void);
Item dom_document_fonts_bridge(void);
Item dom_document_design_mode_bridge(void);
Item dom_document_set_design_mode_bridge(Item);
Item dom_document_exec_command_bridge(Item, Item);
Item dom_document_query_command_bridge(Item, Item);
Item dom_create_tree_walker_bridge(Item, Item);
Item dom_create_tree_walker_filtered_bridge(Item, Item, Item);
Item dom_report_validity_bridge(Item);
Item dom_form_submit_bridge(Item);
Item dom_form_request_submit_bridge(Item, Item);

#ifdef __cplusplus
}
#endif
