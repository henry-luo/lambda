#pragma once

/**
 * dom_realm_hooks.h — the core callbacks a JS realm installer publishes.
 *
 * ES33 splits *what a DOM object is* from *how a realm exposes it*. These
 * constructor bodies build DOM-backed values and therefore stay in the core;
 * the realm installer in lambda/js/js_dom_realm.cpp chooses which realm
 * exposes `DocumentFragment`, `XPathEvaluator`, `Option`, `KeyframeEffect`,
 * and `Animation`. Keeping them behind one small header lets the installers
 * avoid pulling DOM algorithms (XPath, option selectedness, animation state)
 * out with them.
 */

#include "lambda/lambda.h"

/** `new DocumentFragment()` — a detached fragment on the current document. */
extern "C" Item dom_document_fragment_ctor(void);

/** `new Comment(data)` — a detached CharacterData comment on the current document. */
extern "C" Item dom_comment_ctor(Item data);
extern "C" Item dom_text_ctor(Item data);

/** `new XPathEvaluator()` — the evaluator object with its methods bound. */
extern "C" Item dom_xpath_evaluator_ctor(void);

/** `new Option(text, value, defaultSelected, selected)` — an <option> element. */
extern "C" Item dom_option_ctor(Item text_arg, Item value_arg,
                                 Item def_sel_arg, Item sel_arg);

/** Web Animations constructors share Element.animate's native state path. */
extern "C" Item dom_keyframe_effect_ctor(Item target, Item keyframes, Item options);
extern "C" Item dom_animation_ctor(Item effect);
extern "C" Item dom_web_animation_cancel(void);

/** `Image(width?, height?)` — a detached HTMLImageElement. */
extern "C" Item dom_image_constructor_body(Item callee, Item this_value,
                                             Item* args, int argc,
                                             uint64_t* result_home);

/** `new DOMMatrix()` / `new DOMPoint()` — geometry values the realm exposes. */
extern "C" Item dom_matrix_constructor(Item init);
extern "C" Item dom_point_constructor(Item x, Item y, Item z, Item w);
Item dom_create_matrix_2d(const float* coefficients);
void dom_install_matrix_2d_members(Item prototype);

enum class DomShadowProperty {
    root, assigned_element_slot, assigned_text_slot, host, mode, delegates_focus, style_sheets,
    slot_assignment, active_element, clonable, serializable
};
Item dom_read_shadow_property(Item receiver, DomShadowProperty property);
Item dom_parse_html_unsafe(Item markup, Item options);
Item dom_set_html_unsafe(Item receiver, Item markup, Item options, bool shadow);
Item dom_get_html(Item receiver, Item options, bool shadow);
Item dom_slot_assigned_nodes(Item receiver, Item options, bool elements_only);
Item dom_slot_assign(Item receiver, const Item* args, int count);
void dom_install_html_resource_handlers(Item prototype);
void dom_install_html_script_properties(Item prototype);
void dom_install_html_hidden(Item prototype);
void dom_install_html_inert(Item prototype);
void dom_install_html_popover(Item prototype);
void dom_install_html_button_properties(Item prototype);
void dom_install_html_template_properties(Item prototype);

enum class DomLabelProperty { labels, control, form };
Item dom_read_label_property(Item receiver, const char* interface_name, DomLabelProperty property);

/** Body behind `Element.prototype.animate`. */
extern "C" Item dom_element_animate(Item keyframes_item, Item options_item);
extern "C" Item dom_element_get_animations(Item options);

/**
 * The HTML tag -> WebIDL constructor-name table, read out by index so the
 * realm installer can publish each interface without the table itself
 * leaving the core (it also drives per-element prototype selection there).
 */
extern "C" int dom_html_interface_count(void);
extern "C" const char* dom_html_interface_ctor_name(int index);
extern "C" const char* dom_html_interface_name(void* element);

/** window.prompt() — dequeues a harness-seeded answer; core behaviour. */
extern "C" Item dom_window_prompt(Item message_item, Item default_item);

// Realm installers, implemented in lambda/js/js_dom_realm.cpp. The core calls
// these when it binds a document that has a browsing context; each is a no-op
// for a document with no JS realm.
extern "C" void dom_install_collection_globals(void);
extern "C" void dom_install_web_animation_globals(void);
extern "C" void dom_install_option_constructor(void);
extern "C" void dom_install_image_constructor(void);
extern "C" void dom_install_window_dialog_globals(void);
extern "C" void dom_install_window_computed_style_global(void);
extern "C" void dom_install_window_font_global(void);
extern "C" void dom_install_window_scroll_globals(void);
extern "C" void dom_install_custom_elements_global(void);
extern "C" void dom_install_history_interface(Item global, Item history);
extern "C" void dom_install_window_location_global(Item global);
Item dom_location_for_document(Item document);
extern "C" void dom_tree_walker_install_interface(Item prototype);
extern "C" void dom_node_iterator_install_interface(Item prototype);
extern "C" void dom_document_install_traversal_interface(Item prototype);
extern "C" void dom_implementation_install_interface(Item prototype);
extern "C" void dom_bind_interface_prototype(Item global, Item object, const char* name);

/** The frame windows of the active document, as a fresh array. */
extern "C" Item dom_collect_frame_windows_array(void);
extern "C" int64_t dom_update_window_frame_count(int64_t count);
Item dom_window_top();

/** Automation hooks: `__lambda_testdriver_key`, `__lambda_set_editing_behavior`. */
extern "C" Item dom_testdriver_key(Item key_item, Item shift_item, Item ctrl_item, Item alt_item, Item meta_item);
extern "C" Item dom_testdriver_key_up(Item key_item, Item shift_item, Item ctrl_item, Item alt_item, Item meta_item);
extern "C" Item dom_testdriver_pointer(Item type, Item x, Item y, Item button);
extern "C" Item dom_testdriver_scroll(Item x_item, Item y_item,
                                        Item delta_x_item, Item delta_y_item);
extern "C" Item dom_testdriver_touch(Item target_item, Item type_item,
                                       Item x_item, Item y_item);
extern "C" Item dom_set_editing_behavior(Item behavior_item);

extern "C" void dom_install_window_frames_global(void);
extern "C" void dom_install_testdriver_globals(void);

/** DOMParser / XMLSerializer constructor bodies and their published methods. */
extern "C" Item dom_parser_constructor(void);
extern "C" Item dom_parser_parse_from_string(Item markup_item, Item mime_item);
extern "C" Item dom_xml_serializer_constructor(void);
extern "C" Item dom_xml_serializer_serialize_to_string(Item node_item);
Item dom_parse_response_document(const char* source, bool xml);

extern "C" void dom_install_dom_parser_global(void);
extern "C" void dom_install_xml_serializer_global(void);

/** window.getSelection() body — the Selection object is core. */
extern "C" Item dom_global_get_selection(void);

/** document.createRange() body, and the selectionchange flush the realm binds. */
extern "C" Item dom_create_range(void);
extern "C" Item dom_flush_selectionchange(Item this_val, Item* args, int argc);

extern "C" void dom_selection_install_globals(void);
