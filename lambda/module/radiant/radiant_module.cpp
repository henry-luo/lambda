#include "radiant_runtime_init.hpp"
#include "event_adapter.hpp"
#include "../../jube/jube_registry.h"
#include "lambda/input/css/dom_element.hpp"
#include "lambda/io/input-allocation-context.h"
#include "lambda/core/mark_reader.hpp"
#include "../../runtime/lambda-error.h"
#include "../../runtime/interp.hpp"
#include "../../runtime/transpiler.hpp"
#include "../../runtime/runtime-state.h"
#include "../../runtime/activation.h"
#include "../../runtime/document_host.hpp"
#include "../../js/js_runtime.h"
#include "../../js/js_runtime_state.hpp"
#include "../../js/js_event_loop.h"
#include "radiant_host_api.hpp"
#include "radiant_dom_bridge.hpp"
#include "radiant/gl_core.hpp"
#include "../../dom/dom_style.h"
#include "../../dom/dom_host_engine.h"
#include "../../dom/dom.h"
#include "../../dom/dom_collection_types.h"
#include "../../dom/dom_event_host.h"
#include "../../dom/dom_engine.h"
#include "../../dom/dom_observers.h"
#include "radiant_input_value.hpp"
#include "script_runner_host.hpp"
#include "radiant_image_job.hpp"
#include "radiant_paint_adapter.hpp"
#include "radiant/tagged.hpp"
#include "radiant/layout.hpp"
#include "radiant/render.hpp"
#include "radiant/svg_animation.hpp"
#include "radiant/geomap.hpp"
#include "radiant/geomap_style.hpp"
#include "lib/color.h"
#include "radiant/event.hpp"
#include "radiant/event_host.hpp"
#include "radiant/event_navigation_host.hpp"
#include "radiant/event_reconcile_host.hpp"
#include "radiant/event_sim_controller_host.hpp"
#include "radiant/clipboard.hpp"
#include "radiant/radiant.hpp"
#include "radiant/audio.hpp"
#include "radiant/audio_capture.hpp"
#include "radiant/document_clock.hpp"
#include "radiant/scroll_observer.hpp"
#include "radiant/scroll_request.hpp"
#include "radiant/layout_host.hpp"
#include "../../runtime/lambda-stack.h"
#include "radiant/pdf_export_host.hpp"
#include "radiant/export_runtime_host.hpp"
#include "pdf_export_adapter.hpp"
#include "radiant/speech_event_host.hpp"
#include "speech_event_adapter.hpp"
#include "scene3d_control_adapter.hpp"
#include "source_position_adapter.hpp"
#include "devtools_adapter.hpp"
#include "state_store_adapter.hpp"
#include "editing_dom_adapter.hpp"
#include "script_loop_adapter.hpp"
#include "loader_runtime_adapter.hpp"
#include "reactive_render_adapter.hpp"
#include "radiant/dom_mutation_prepare.hpp"
#include "radiant/scene3d/scene3d_physics_event_host.hpp"
#include "scene3d_physics_event_adapter.hpp"
#include "radiant/scene3d/scene3d_navigation_event_host.hpp"
#include "scene3d_navigation_adapter.hpp"
#include "export_transform_adapter.hpp"
#include "radiant/event_sim_script_host.hpp"
#include "event_sim_script_adapter.hpp"
#include "radiant/resource_observer.hpp"
#include "../../runtime/value_builder.hpp"
#include "../../runtime/lambda-number-runtime.hpp"
#include "radiant/speech.hpp"
#include "radiant/scene3d/scene3d.hpp"
#include "radiant/rdt_video.h"
#include "lib/log.h"
#include "lib/mem.h"
#include "lib/mem_context.h"
#include "lib/mem_factory.h"
#include "lib/mempool.h"
#include "lib/math_utils.h"
#include "lib/str.h"
#include "lib/byte_builder.h"
#include "lib/lru_cache.h"
#include "lib/font/font_math.h"
#include "lib/image.h"
#include "lib/endian.h"
#include "../../runtime/side_stack.h"
#include "../../runtime/gc/gc_heap.h"
#include "lib/url.h"
#include <limits.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <utf8proc.h>
#include <uv.h>

String* heap_create_name(const char* name, size_t len);

extern void free_document(DomDocument* doc);
RADIANT_C_API Item radiant_dom_wrap_node(void* dom_elem);
RADIANT_C_API void* radiant_dom_unwrap_node(Item item);
RADIANT_C_API int radiant_dom_host_get_property(Item object, Item key, Item* out);
RADIANT_C_API int radiant_dom_host_set_property(Item object, Item key, Item value, Item* out);
RADIANT_C_API int radiant_dom_host_has_property(Item object, Item key, Item* out);
RADIANT_C_API int radiant_dom_host_delete_property(Item object, Item key, Item* out);
RADIANT_C_API int radiant_dom_host_own_property_descriptor(Item object, Item key, Item* out);
RADIANT_C_API int radiant_dom_host_own_property_names(Item object, Item* out);
RADIANT_C_API Item radiant_dom_host_prototype(Item object);
RADIANT_C_API void radiant_dom_host_invalidate(Item object);
RADIANT_C_API int radiant_dom_document_host_get_property(Item object, Item key, Item* out);
RADIANT_C_API int radiant_dom_document_host_set_property(Item object, Item key, Item value, Item* out);
RADIANT_C_API int radiant_dom_document_host_has_property(Item object, Item key, Item* out);
RADIANT_C_API int radiant_dom_document_host_delete_property(Item object, Item key, Item* out);
RADIANT_C_API int radiant_dom_document_host_own_property_descriptor(Item object, Item key, Item* out);
RADIANT_C_API int radiant_dom_document_host_own_property_names(Item object, Item* out);
RADIANT_C_API Item radiant_dom_document_host_prototype(Item object);

const JubeHostAPI* radiant_host_api = nullptr;
extern __thread EvalContext* context;
extern __thread Context* input_context;
extern "C" bool radiant_dispatch_submit_event_from_script(void* form_node,
                                                            void* submitter_node);

// F31: the module declares no extern into a DOM body. These nine were the last
// direct entries -- form validation and reset, the form-data collector, submit
// navigation, the popover trio and scrollIntoView -- and each now crosses the
// host API like everything else (ES34). The three that already had slots used
// them; the six that did not were added to the table's additive tail.
#define dom_check_validity_bridge radiant_host_api->dom_catalog->check_validity_bridge
#define dom_form_reset_bridge radiant_host_api->dom_catalog->form_reset_bridge
#define dom_scroll_into_view_bridge radiant_host_api->dom_catalog->scroll_into_view_bridge
#define js_formdata_collect_form_entries radiant_host_api->dom_catalog->formdata_collect_form_entries
#define dom_focus_first_invalid_form_control radiant_host_api->dom_catalog->focus_first_invalid_form_control
#define dom_navigate_submit_target radiant_host_api->dom_catalog->navigate_submit_target
#define dom_popover_target_for_button radiant_host_api->dom_catalog->popover_target_for_button
#define dom_popover_target_action radiant_host_api->dom_catalog->popover_target_action
#define dom_activate_popover radiant_host_api->dom_catalog->activate_popover_native
#define dom_notify_mutation radiant_host_api->dom_catalog->notify_mutation
#define dom_set_option_selected radiant_host_api->dom_catalog->set_option_selected_dirty
#define dom_select_set_selected_index radiant_host_api->dom_catalog->select_set_selected_index_bridge

extern "C" Item vmap_new(void);
extern "C" Item vmap_set(Item vmap_item, Item key, Item value);
Item vmap_get_by_item(VMap* vm, Item key);

// Rich graph ports may sit below nested table/tbody/tr wrappers; keep traversal
// bounded while exposing enough laid-out ancestry for semantic attachment.
#define RADIANT_VELMT_CHILD_DEPTH 32
#define RADIANT_VELMT_MAGIC 0x56454c4d54ULL

typedef struct RadiantVelmtHost {
    uint64_t magic;
    uint64_t pass_id;
    int depth;
    RadiantVelmt velmt;
} RadiantVelmtHost;

typedef struct RadiantCustomPaintResource : DomDocumentResourceData {
    CustomLayoutPaintState paint;
    Item* roots;
    int root_count;
    Heap* owner_heap;
} RadiantCustomPaintResource;

typedef struct RadiantLayoutResource : DomDocumentResourceData {
    UiContext ui_context;
} RadiantLayoutResource;

static uint64_t g_radiant_velmt_next_pass_id = 1;
static THREAD_LOCAL uint64_t g_radiant_velmt_active_pass_id = 0;

RADIANT_C_API const void* radiant_velmt_host_type(void);

Item radiant_string_item(const char* value) {
    return value ? (Item){.item = s2it(heap_create_name(value))} : ItemNull;
}

static Item radiant_string_item_n(const char* value, size_t length) {
    return value ? (Item){.item = s2it(heap_create_name(value, length))} : ItemNull;
}

static Item radiant_int_item(int64_t value) {
    return (Item){.item = i2it(value)};
}

static Item radiant_bool_item(bool value) {
    return (Item){.item = b2it(value ? 1 : 0)};
}

static Item radiant_float_item(double value) {
    return push_d(value);
}

static Item radiant_key_item(const char* key) {
    return radiant_string_item(key);
}

Item radiant_obj_new(void) {
    return vmap_new();
}

static void radiant_obj_set(Item obj, const char* key, Item value) {
    if (!radiant_host_api || !radiant_host_api->value || !key) return;
    // key creation can collect a freshly returned nested metric record.
    RootFrame roots(2);
    Rooted<Item> owner(roots, obj), stored(roots, value);
    Item key_item = radiant_key_item(key);
    // Helper records remain plain VMaps so Lambda callbacks can read them
    // without entering JS object storage; the layout handle itself is Velmt.
    if (get_type_id(owner.get()) == LMD_TYPE_VMAP && owner.get().vmap) {
        vmap_set(owner.get(), key_item, stored.get());
        return;
    }
    radiant_host_api->value->property_set(owner.get(), key_item, stored.get());
}

void radiant_rooted_obj_set(Rooted<Item>& rooted_obj, const char* key, Item value) {
    radiant_obj_set(rooted_obj.get(), key, value);
}

static void radiant_rooted_obj_set_optional_float(Rooted<Item>& rooted_obj,
                                                   const char* key, float value) {
    radiant_rooted_obj_set(rooted_obj, key,
        value >= 0.0f ? radiant_float_item(value) : ItemNull);
}

static bool radiant_item_is_missing(Item item) {
    return item.item == ItemNull.item || item.item == ITEM_JS_UNDEFINED;
}

static Item radiant_obj_get(Item obj, const char* key) {
    if (!radiant_host_api || !radiant_host_api->value || !key) return ItemNull;
    if (radiant_item_is_missing(obj)) return ItemNull;
    // allocating the lookup key can relocate its owner under precise GC.
    RootFrame roots(1);
    Rooted<Item> owner(roots, obj);
    Item key_item = radiant_key_item(key);
    obj = owner.get();
    if (get_type_id(obj) == LMD_TYPE_MAP && obj.map) {
        // Lambda custom-layout callbacks may return plain result maps; JS
        // property_get assumes JS object metadata and cannot read those maps.
        return map_get(obj.map, key_item);
    }
    if (get_type_id(obj) == LMD_TYPE_VMAP && obj.vmap) {
        return vmap_get_by_item(obj.vmap, key_item);
    }
    if (get_type_id(obj) == LMD_TYPE_VELMT && obj.velmt) {
        // Custom-layout callbacks execute in Lambda without a JS realm. Use the
        // carrier's Lambda projection so a Velmt read cannot lazily create one.
        return item_attr(obj, key);
    }
    return radiant_host_api->value->property_get(obj, key_item);
}

static Item radiant_array_new_item(int capacity) {
    RootFrame roots(1);
    Rooted<Array*> rooted_arr(roots, (Array*)NULL);
    Array* arr = array();
    rooted_arr.set(arr);
    if (arr && capacity > 0) {
        Item* items = (Item*)heap_data_calloc((size_t)capacity * sizeof(Item));
        arr = rooted_arr.get();
        arr->items = items;
        arr->capacity = capacity;
    }
    return rooted_arr.get() ? (Item){.array = rooted_arr.get()} : ItemNull;
}

static void radiant_array_push_item(Item array_item, Item value) {
    if (get_type_id(array_item) != LMD_TYPE_ARRAY || !array_item.array) return;
    Array* arr = array_item.array;
    if (arr->length >= arr->capacity) {
        log_error("CUSTOM_LAYOUT_ARRAY_CAPACITY_EXCEEDED length=%lld capacity=%lld",
                  (long long)arr->length, (long long)arr->capacity);
        return;
    }
    arr->items[arr->length++] = value;
}

static Item radiant_obj_get_alias(Item obj, const char* primary_key, const char* alias_key) {
    Item value = radiant_obj_get(obj, primary_key);
    if (radiant_item_is_missing(value) && alias_key) {
        value = radiant_obj_get(obj, alias_key);
    }
    return radiant_item_is_missing(value) ? ItemNull : value;
}

static bool radiant_item_to_int(Item item, int* out);
static Heap* radiant_custom_layout_heap(const CustomLayoutContext* layout_context);

static void radiant_custom_paint_clear(RadiantCustomPaintResource* resource) {
    if (!resource) return;
    if (resource->roots && resource->owner_heap && resource->owner_heap->gc) {
        for (int i = 0; i < resource->root_count; i++) {
            // Document teardown may run outside the callback's thread-local
            // EvalContext, so roots must be removed from their actual owner.
            gc_unregister_root(resource->owner_heap->gc, &resource->roots[i].item);
        }
    }
    if (resource->roots) mem_free(resource->roots);
    if (resource->paint.layers) mem_free(resource->paint.layers);
    resource->roots = nullptr;
    resource->root_count = 0;
    resource->paint.layers = nullptr;
    resource->paint.layer_count = 0;
    resource->paint.has_intrinsic_measurement = false;
}

static void radiant_custom_paint_destroy(DomDocumentResourceData* data) {
    RadiantCustomPaintResource* resource = (RadiantCustomPaintResource*)data;
    if (!resource) return;
    radiant_custom_paint_clear(resource);
    mem_free(resource);
}

static RadiantCustomPaintResource* radiant_custom_paint_resource(
    const CustomLayoutContext* context) {
    if (!context || !context->parent || !context->parent->doc) return nullptr;
    if (context->parent->custom_layout_paint_prop()) {
        CustomLayoutPaintState* paint =
            (CustomLayoutPaintState*)context->parent->custom_layout_paint_prop();
        return (RadiantCustomPaintResource*)paint;
    }

    RadiantCustomPaintResource* resource = (RadiantCustomPaintResource*)mem_calloc(
        1, sizeof(RadiantCustomPaintResource), MEM_CAT_LAYOUT);
    if (!resource) return nullptr;
    resource->owner_heap = radiant_custom_layout_heap(context);
    if (!resource->owner_heap) {
        mem_free(resource);
        return nullptr;
    }
    if (!dom_document_add_resource(context->parent->doc, resource,
                                   radiant_custom_paint_destroy)) {
        mem_free(resource);
        return nullptr;
    }
    resource->paint.resource = lam::up(resource);
    context->parent->set_custom_layout_paint_prop(&resource->paint);
    return resource;
}

static bool radiant_custom_layout_parse_paint_layers(const CustomLayoutContext* context,
                                                     Item result_item) {
    Item layers_item = radiant_obj_get(result_item, "paint_layers");
    if (radiant_item_is_missing(layers_item)) {
        if (context && context->parent && context->parent->custom_layout_paint_prop()) {
            // A later reflow may stop returning generated paint; clear the prior
            // result so stale subscenes cannot survive merely because the field is absent.
            radiant_custom_paint_clear((RadiantCustomPaintResource*)
                context->parent->custom_layout_paint_prop());
        }
        return true;
    }
    if (get_type_id(layers_item) != LMD_TYPE_ARRAY || !layers_item.array) {
        log_error("CUSTOM_LAYOUT_LAMBDA_PAINT: result.paint_layers must be an array");
        return false;
    }

    int layer_count = (int)layers_item.array->length; // INT_CAST_OK: Lambda array length is bounded by native allocation limits below.
    Item* roots = nullptr;
    CustomLayoutPaintLayer* layers = nullptr;
    if (layer_count > 0) {
        roots = (Item*)mem_calloc((size_t)layer_count, sizeof(Item), MEM_CAT_LAYOUT);
        layers = (CustomLayoutPaintLayer*)mem_calloc(
            (size_t)layer_count, sizeof(CustomLayoutPaintLayer), MEM_CAT_LAYOUT);
        if (!roots || !layers) {
            if (roots) mem_free(roots);
            if (layers) mem_free(layers);
            log_error("CUSTOM_LAYOUT_LAMBDA_PAINT: failed to allocate %d retained layers",
                      layer_count);
            return false;
        }
    }

    for (int i = 0; i < layer_count; i++) {
        Item layer_item = layers_item.array->items[i];
        Item content = radiant_obj_get(layer_item, "content");
        if (get_type_id(content) != LMD_TYPE_ELEMENT || !content.element) {
            log_error("CUSTOM_LAYOUT_LAMBDA_PAINT: layer %d content must be an element", i);
            if (roots) mem_free(roots);
            if (layers) mem_free(layers);
            return false;
        }
        int z = 0;
        radiant_item_to_int(radiant_obj_get(layer_item, "z"), &z);
        roots[i] = content;
        layers[i].content = lam::up(content.element);
        layers[i].z = z;
        layers[i].order = i;
    }

    RadiantCustomPaintResource* resource = radiant_custom_paint_resource(context);
    if (!resource) {
        if (roots) mem_free(roots);
        if (layers) mem_free(layers);
        log_error("CUSTOM_LAYOUT_LAMBDA_PAINT: failed to attach document resource");
        return false;
    }
    // Reflow replaces the complete generated layer set; retaining old roots
    // would keep stale SVG trees alive across every interaction.
    radiant_custom_paint_clear(resource);
    for (int i = 0; i < layer_count; i++) {
        gc_register_root(resource->owner_heap->gc, &roots[i].item);
    }
    resource->roots = roots;
    resource->root_count = layer_count;
    resource->paint.layers = lam::own_arr(layers);
    resource->paint.layer_count = layer_count;
    return true;
}

static bool radiant_item_to_float(Item item, float* out) {
    if (!out) return false;
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_INT || type == LMD_TYPE_INT64 ||
        type == LMD_TYPE_FLOAT ||
        type == LMD_TYPE_NUM_SIZED || type == LMD_TYPE_UINT64) {
        *out = (float)it2d(item);
        return true;
    }
    return false;
}

static bool radiant_item_to_index(Item item, int* out) {
    if (!out) return false;
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_INT || type == LMD_TYPE_INT64 ||
        type == LMD_TYPE_FLOAT ||
        type == LMD_TYPE_NUM_SIZED || type == LMD_TYPE_UINT64) {
        int64_t value = it2i(item);
        if (value < 0 || value > INT_MAX) return false;
        *out = (int)value; // INT_CAST_OK: child indexes are bounded to native registry array slots.
        return true;
    }
    return false;
}

static bool radiant_item_to_int(Item item, int* out) {
    if (!out) return false;
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_INT || type == LMD_TYPE_INT64 ||
        type == LMD_TYPE_FLOAT ||
        type == LMD_TYPE_NUM_SIZED || type == LMD_TYPE_UINT64) {
        int64_t value = it2i(item);
        if (value < INT_MIN || value > INT_MAX) return false;
        *out = (int)value; // INT_CAST_OK: z-index is stored in PositionProp as native int.
        return true;
    }
    return false;
}

static void radiant_layout_collect_text(DomNode* node, StrBuf* text) {
    if (!node || !text) return;
    if (node->is_text()) {
        DomText* text_node = node->as_text();
        if (text_node && text_node->text && text_node->length > 0) {
            strbuf_append_str_n(text, text_node->text, text_node->length);
        }
        return;
    }
    if (!node->is_element()) return;
    DomElement* elem = node->as_element();
    for (DomNode* child = elem->first_child; child; child = child->next_sibling) {
        radiant_layout_collect_text(child, text);
    }
}

static Item radiant_layout_text_item(DomNode* node) {
    if (!node) return radiant_string_item("");
    StrBuf* text = strbuf_new();
    if (!text) return radiant_string_item("");
    radiant_layout_collect_text(node, text);
    Item result = radiant_string_item(text->str ? text->str : "");
    strbuf_free(text);
    return result;
}

static Item radiant_layout_edges_item(const RadiantVelmtEdges* edges) {
    if (!radiant_host_api || !radiant_host_api->value || !edges) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> rooted_obj(roots, radiant_obj_new());
    radiant_rooted_obj_set(rooted_obj, "left", radiant_float_item(edges->left));
    radiant_rooted_obj_set(rooted_obj, "right", radiant_float_item(edges->right));
    radiant_rooted_obj_set(rooted_obj, "top", radiant_float_item(edges->top));
    radiant_rooted_obj_set(rooted_obj, "bottom", radiant_float_item(edges->bottom));
    return rooted_obj.get();
}

static Item radiant_layout_box_item(const RadiantVelmtBox* box) {
    if (!radiant_host_api || !radiant_host_api->value || !box) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> rooted_obj(roots, radiant_obj_new());
    radiant_rooted_obj_set(rooted_obj, "x", radiant_float_item(box->x));
    radiant_rooted_obj_set(rooted_obj, "y", radiant_float_item(box->y));
    radiant_rooted_obj_set(rooted_obj, "width", radiant_float_item(box->width));
    radiant_rooted_obj_set(rooted_obj, "height", radiant_float_item(box->height));
    return rooted_obj.get();
}

static Item radiant_layout_attrs_item(DomElement* elem) {
    if (!radiant_host_api || !radiant_host_api->value || !elem) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> rooted_attrs(roots, radiant_obj_new());
    int attr_count = 0;
    const char** names = elem->attribute_names(&attr_count);
    for (int i = 0; names && i < attr_count; i++) {
        const char* name = names[i];
        if (!name) continue;
        const char* value = elem->get_attribute(name);
        radiant_rooted_obj_set(rooted_attrs, name, radiant_string_item(value ? value : ""));
    }
    return rooted_attrs.get();
}

typedef struct RadiantStyleSnapshotContext {
    uint64_t* style_root;
} RadiantStyleSnapshotContext;

static bool radiant_layout_style_snapshot_callback(StyleNode* node, void* context) {
    if (!node || !node->winning_decl || !context) return true;
    CssDeclaration* decl = node->winning_decl;
    const char* name = decl->property_name ? decl->property_name :
        css_property_spelling_from_code(decl->property_code);
    if (!name || !decl->value_text) return true;

    RadiantStyleSnapshotContext* snapshot = (RadiantStyleSnapshotContext*)context;
    Item style = (Item){.item = snapshot->style_root ? *snapshot->style_root : ItemNull.item};
    radiant_obj_set(style, name,
        radiant_string_item_n(decl->value_text, decl->value_text_len));
    return true;
}

static Item radiant_layout_style_item(DomElement* elem) {
    if (!radiant_host_api || !radiant_host_api->value) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> rooted_style(roots, radiant_obj_new());
    if (!elem || !elem->specified_style || !elem->specified_style->tree) return rooted_style.get();

    RadiantStyleSnapshotContext context;
    context.style_root = rooted_style.home();
    style_tree_foreach(elem->specified_style, radiant_layout_style_snapshot_callback, &context);
    return rooted_style.get();
}

static Item radiant_layout_velmt_host_item_depth(const RadiantVelmt* velmt, int depth);
static Item radiant_layout_view_children_item(View* view, int depth);
static int radiant_layout_view_child_count(View* view);

static bool radiant_is_velmt_host_item(Item item) {
    return get_type_id(item) == LMD_TYPE_VELMT &&
        virtual_host_type(item) == radiant_velmt_host_type();
}

static RadiantVelmtHost* radiant_velmt_host_from_item(Item item) {
    if (!radiant_is_velmt_host_item(item)) return nullptr;
    RadiantVelmtHost* host = (RadiantVelmtHost*)virtual_host_data(item);
    if (!host || host->magic != RADIANT_VELMT_MAGIC) return nullptr;
    return host;
}

static RadiantVelmtHost* radiant_velmt_host_active_from_item(Item item) {
    RadiantVelmtHost* host = radiant_velmt_host_from_item(item);
    if (!host || host->pass_id == 0 ||
        host->pass_id != g_radiant_velmt_active_pass_id) {
        return nullptr;
    }
    return host;
}

static void radiant_velmt_host_destroy(void* native) {
    RadiantVelmtHost* host = (RadiantVelmtHost*)native;
    if (!host) return;
    host->magic = 0;
    mem_free(host);
}

static bool radiant_layout_attr_is_internal(const char* name) {
    return name && strncmp(name, "__lambda_", 9) == 0;
}

static const char* radiant_layout_attr_name_at(DomElement* elem, int64_t wanted) {
    if (!elem || wanted < 0) return nullptr;
    int source_count = 0;
    const char** names = elem->attribute_names(&source_count);
    int64_t visible = 0;
    for (int i = 0; names && i < source_count; i++) {
        if (radiant_layout_attr_is_internal(names[i])) continue;
        if (visible++ == wanted) return names[i];
    }
    return nullptr;
}

static int64_t radiant_layout_velmt_attr_count(void* data) {
    RadiantVelmtHost* host = (RadiantVelmtHost*)data;
    if (!host || host->magic != RADIANT_VELMT_MAGIC ||
            host->pass_id != g_radiant_velmt_active_pass_id) return 0;
    int source_count = 0;
    const char** names = host->velmt.element
        ? host->velmt.element->attribute_names(&source_count) : nullptr;
    int64_t visible = 0;
    for (int i = 0; names && i < source_count; i++) {
        if (!radiant_layout_attr_is_internal(names[i])) visible++;
    }
    return visible;
}

static VirtualOpStatus radiant_layout_velmt_attr_get(void* data, Item key,
                                                      Item* out) {
    RadiantVelmtHost* host = (RadiantVelmtHost*)data;
    if (!host || host->magic != RADIANT_VELMT_MAGIC ||
            host->pass_id != g_radiant_velmt_active_pass_id || !out ||
            !is_text_type_id(get_type_id(key))) return VIRTUAL_OP_MISSING;
    DomElement* elem = host->velmt.element;
    const char* chars = key.get_chars();
    uint32_t length = key.get_len();
    int source_count = 0;
    const char** names = elem ? elem->attribute_names(&source_count) : nullptr;
    for (int i = 0; names && i < source_count; i++) {
        const char* name = names[i];
        if (!name || radiant_layout_attr_is_internal(name) ||
                strlen(name) != length || memcmp(name, chars, length) != 0) continue;
        const char* value = elem->get_attribute(name);
        *out = radiant_string_item(value ? value : "");
        return VIRTUAL_OP_OK;
    }
    return VIRTUAL_OP_MISSING;
}

static VirtualOpStatus radiant_layout_readonly_set(
        void* data, Item key, Item value, Item* out) {
    (void)data; (void)key; (void)value; (void)out;
    return VIRTUAL_OP_READONLY;
}

static VirtualOpStatus radiant_layout_attr_has(void* data, Item key, bool* out) {
    Item ignored = ItemNull;
    VirtualOpStatus status = radiant_layout_velmt_attr_get(data, key, &ignored);
    if (out) *out = status == VIRTUAL_OP_OK;
    return status == VIRTUAL_OP_ERROR ? status : VIRTUAL_OP_OK;
}

static VirtualOpStatus radiant_layout_readonly_remove(
        void* data, Item key, bool* out) {
    (void)data; (void)key;
    if (out) *out = false;
    return VIRTUAL_OP_READONLY;
}

static VirtualOpStatus radiant_layout_attr_key_at(void* data, int64_t index,
                                                   Item* out) {
    RadiantVelmtHost* host = (RadiantVelmtHost*)data;
    const char* name = host && host->magic == RADIANT_VELMT_MAGIC &&
        host->pass_id == g_radiant_velmt_active_pass_id
        ? radiant_layout_attr_name_at(host->velmt.element, index) : nullptr;
    if (!name || !out) return out ? VIRTUAL_OP_MISSING : VIRTUAL_OP_ERROR;
    *out = radiant_string_item(name);
    return VIRTUAL_OP_OK;
}

static VirtualOpStatus radiant_layout_attr_value_at(void* data, int64_t index,
                                                     Item* out) {
    RadiantVelmtHost* host = (RadiantVelmtHost*)data;
    const char* name = host && host->magic == RADIANT_VELMT_MAGIC &&
        host->pass_id == g_radiant_velmt_active_pass_id
        ? radiant_layout_attr_name_at(host->velmt.element, index) : nullptr;
    if (!name || !out) return out ? VIRTUAL_OP_MISSING : VIRTUAL_OP_ERROR;
    const char* value = host->velmt.element->get_attribute(name);
    *out = radiant_string_item(value ? value : "");
    return VIRTUAL_OP_OK;
}

static VirtualOpStatus radiant_layout_velmt_tag(void* data, Item* out) {
    RadiantVelmtHost* host = (RadiantVelmtHost*)data;
    if (!host || host->magic != RADIANT_VELMT_MAGIC ||
            host->pass_id != g_radiant_velmt_active_pass_id || !out) {
        return VIRTUAL_OP_MISSING;
    }
    *out = radiant_string_item(host->velmt.view ? host->velmt.view->node_name() : "");
    return VIRTUAL_OP_OK;
}

static VirtualOpStatus radiant_layout_velmt_namespace(void* data, Item* out) {
    RadiantVelmtHost* host = (RadiantVelmtHost*)data;
    if (!host || host->magic != RADIANT_VELMT_MAGIC ||
            host->pass_id != g_radiant_velmt_active_pass_id || !out ||
            !host->velmt.element) return VIRTUAL_OP_MISSING;
    const char* uri = host->velmt.element->get_attribute("__lambda_ns_uri");
    if (!uri || !uri[0]) return VIRTUAL_OP_MISSING;
    *out = radiant_string_item(uri);
    return VIRTUAL_OP_OK;
}

static int64_t radiant_layout_velmt_child_count(void* data) {
    RadiantVelmtHost* host = (RadiantVelmtHost*)data;
    if (!host || host->magic != RADIANT_VELMT_MAGIC ||
            host->pass_id != g_radiant_velmt_active_pass_id || host->depth <= 0) return 0;
    return radiant_layout_view_child_count(host->velmt.view);
}

static VirtualOpStatus radiant_layout_child_item_at(View* view, int depth,
                                                     int64_t index, Item* out) {
    if (!out || index < 0 || depth <= 0 || !view || !view->is_element()) {
        return VIRTUAL_OP_MISSING;
    }
    DomElement* elem = view->as_element();
    int64_t visible = 0;
    for (DomNode* child = elem->first_child; child; child = child->next_sibling) {
        View* child_view = (View*)child;
        if (!child_view || child_view->view_type == RDT_VIEW_NONE) continue;
        if (visible++ != index) continue;
        RadiantVelmt child_velmt;
        custom_layout_fill_radiant_velmt_from_view(
            &child_velmt, child_view, (int)index, false); // INT_CAST_OK: bounded layout child index.
        *out = radiant_layout_velmt_host_item_depth(&child_velmt, depth - 1);
        return get_type_id(*out) == LMD_TYPE_VELMT ? VIRTUAL_OP_OK : VIRTUAL_OP_ERROR;
    }
    return VIRTUAL_OP_MISSING;
}

static VirtualOpStatus radiant_layout_velmt_child_get(void* data, int64_t index,
                                                       Item* out) {
    RadiantVelmtHost* host = (RadiantVelmtHost*)data;
    if (!host || host->magic != RADIANT_VELMT_MAGIC ||
            host->pass_id != g_radiant_velmt_active_pass_id || host->depth <= 0 ||
            !out) return VIRTUAL_OP_MISSING;
    return radiant_layout_child_item_at(host->velmt.view, host->depth, index, out);
}

static VirtualOpStatus radiant_layout_readonly_array_set(
        void* data, int64_t index, Item value, Item* out) {
    (void)data; (void)index; (void)value; (void)out;
    return VIRTUAL_OP_READONLY;
}

static VirtualOpStatus radiant_layout_readonly_splice(
        void* data, int64_t start, int64_t remove_count,
        const Item* values, int64_t value_count, Item* out) {
    (void)data; (void)start; (void)remove_count;
    (void)values; (void)value_count; (void)out;
    return VIRTUAL_OP_READONLY;
}

static const VelmtVtable radiant_layout_velmt_vtable = {
    {LAMBDA_VIRTUAL_ABI_VERSION, LMD_TYPE_VELMT, {0, 0, 0},
     nullptr, nullptr, nullptr},
    {radiant_layout_velmt_tag,
     radiant_layout_velmt_namespace,
     {radiant_layout_velmt_attr_get,
      radiant_layout_readonly_set,
      radiant_layout_attr_has,
      radiant_layout_readonly_remove,
      radiant_layout_velmt_attr_count,
      radiant_layout_attr_key_at,
      radiant_layout_attr_value_at},
     {radiant_layout_velmt_child_count,
      radiant_layout_velmt_child_get,
      radiant_layout_readonly_array_set,
      radiant_layout_readonly_splice}}
};

typedef struct RadiantLayoutChildrenHost {
    uint32_t magic;
    uint64_t pass_id;
    View* view;
    int depth;
} RadiantLayoutChildrenHost;

#define RADIANT_LAYOUT_CHILDREN_MAGIC 0x56415252u

static void radiant_layout_children_destroy(void* data) {
    RadiantLayoutChildrenHost* host = (RadiantLayoutChildrenHost*)data;
    if (!host) return;
    host->magic = 0;
    mem_free(host);
}

static bool radiant_layout_children_active(const RadiantLayoutChildrenHost* host) {
    return host && host->magic == RADIANT_LAYOUT_CHILDREN_MAGIC &&
        host->pass_id != 0 && host->pass_id == g_radiant_velmt_active_pass_id;
}

static int64_t radiant_layout_children_count(void* data) {
    RadiantLayoutChildrenHost* host = (RadiantLayoutChildrenHost*)data;
    return radiant_layout_children_active(host) && host->depth > 0
        ? radiant_layout_view_child_count(host->view) : 0;
}

static VirtualOpStatus radiant_layout_children_get(void* data, int64_t index,
                                                    Item* out) {
    RadiantLayoutChildrenHost* host = (RadiantLayoutChildrenHost*)data;
    if (!radiant_layout_children_active(host)) return VIRTUAL_OP_MISSING;
    return radiant_layout_child_item_at(host->view, host->depth, index, out);
}

static const VArrayVtable radiant_layout_children_vtable = {
    {LAMBDA_VIRTUAL_ABI_VERSION, LMD_TYPE_VARRAY, {0, 0, 0},
     radiant_layout_children_destroy, nullptr, nullptr},
    {radiant_layout_children_count,
     radiant_layout_children_get,
     radiant_layout_readonly_array_set,
     radiant_layout_readonly_splice}
};

static Item radiant_layout_velmt_host_item_depth(const RadiantVelmt* velmt, int depth) {
    if (!radiant_host_api || !radiant_host_api->value || !velmt ||
        g_radiant_velmt_active_pass_id == 0) {
        return ItemNull;
    }
    RadiantVelmtHost* host = (RadiantVelmtHost*)mem_calloc(
        1, sizeof(RadiantVelmtHost), MEM_CAT_EVAL);
    if (!host) return ItemNull;
    host->magic = RADIANT_VELMT_MAGIC;
    host->pass_id = g_radiant_velmt_active_pass_id;
    host->depth = depth;
    memcpy(&host->velmt, velmt, sizeof(RadiantVelmt));
    Item obj = radiant_host_api->value->native_object_new(
        (const JubeTypeDef*)radiant_velmt_host_type(), host);
    if (get_type_id(obj) != LMD_TYPE_VELMT) {
        radiant_velmt_host_destroy(host);
        return ItemNull;
    }
    return obj;
}

static Item radiant_velmt_project_property(const RadiantVelmt* velmt, int depth, const char* key) {
    if (!velmt || !key) return ItemNull;
    if (strcmp(key, "index") == 0) return radiant_int_item(velmt->index);
    if (strcmp(key, "tag") == 0 || strcmp(key, "node_name") == 0) {
        return radiant_string_item(velmt->view ? velmt->view->node_name() : "");
    }
    if (strcmp(key, "width") == 0 || strcmp(key, "wd") == 0) {
        return radiant_float_item(velmt->border_box.width);
    }
    if (strcmp(key, "height") == 0 || strcmp(key, "hg") == 0) {
        return radiant_float_item(velmt->border_box.height);
    }
    if (strcmp(key, "box") == 0) return radiant_layout_box_item(&velmt->border_box);
    if (strcmp(key, "children") == 0) {
        return radiant_layout_view_children_item(velmt->view, depth);
    }
    if (strcmp(key, "text") == 0) return radiant_layout_text_item((DomNode*)velmt->view);
    if (strcmp(key, "style") == 0) return radiant_layout_style_item(velmt->element);
    if (strcmp(key, "margin") == 0) return radiant_layout_edges_item(&velmt->margin);
    if (strcmp(key, "border") == 0) return radiant_layout_edges_item(&velmt->border);
    if (strcmp(key, "padding") == 0) return radiant_layout_edges_item(&velmt->padding);
    if (strcmp(key, "id") == 0) {
        return velmt->element ? radiant_string_item(velmt->element->id) : ItemNull;
    }
    if (strcmp(key, "attrs") == 0) {
        return velmt->element ? radiant_layout_attrs_item(velmt->element) : ItemNull;
    }
    return ItemNull;
}

RADIANT_C_API int radiant_velmt_host_get_property(Item object, Item key, Item* out) {
    if (!out) return 0;
    RadiantVelmtHost* host = radiant_velmt_host_active_from_item(object);
    if (!host) {
        // Velmt handles are scoped to one custom layout callback/result parse.
        *out = ItemNull;
        return 1;
    }
    const char* key_name = fn_to_cstr(key);
    if (!key_name) {
        *out = ItemNull;
        return 1;
    }
    *out = radiant_velmt_project_property(&host->velmt, host->depth, key_name);
    return 1;
}

RADIANT_C_API int radiant_velmt_host_set_property(Item object, Item key, Item value, Item* out) {
    (void)object; (void)key; (void)value;
    if (out) *out = ItemNull;
    return 0;
}

RADIANT_C_API int radiant_velmt_host_has_property(Item object, Item key, Item* out) {
    Item value = ItemNull;
    if (!radiant_velmt_host_get_property(object, key, &value)) return 0;
    if (out) *out = radiant_bool_item(!radiant_item_is_missing(value));
    return 1;
}

RADIANT_C_API int radiant_velmt_host_delete_property(Item object, Item key, Item* out) {
    (void)object; (void)key;
    if (out) *out = radiant_bool_item(false);
    return 1;
}

RADIANT_C_API int radiant_velmt_host_own_property_names(Item object, Item* out) {
    (void)object;
    if (!out) return 0;
    static const char* keys[] = {
        "index", "tag", "id", "width", "height", "wd", "hg", "box",
        "children", "text", "style", "margin", "border", "padding", "attrs"
    };
    int key_count = (int)(sizeof(keys) / sizeof(keys[0])); // INT_CAST_OK: fixed small static key table.
    Item arr = radiant_array_new_item(key_count);
    for (int i = 0; i < key_count; i++) {
        radiant_array_push_item(arr, radiant_string_item(keys[i]));
    }
    *out = arr;
    return 1;
}

RADIANT_C_API int radiant_velmt_host_own_property_descriptor(Item object, Item key, Item* out) {
    Item value = ItemNull;
    if (!out || !radiant_velmt_host_get_property(object, key, &value) ||
        radiant_item_is_missing(value)) {
        return 0;
    }
    Item desc = radiant_obj_new();
    radiant_obj_set(desc, "value", value);
    radiant_obj_set(desc, "writable", radiant_bool_item(false));
    radiant_obj_set(desc, "enumerable", radiant_bool_item(true));
    radiant_obj_set(desc, "configurable", radiant_bool_item(false));
    *out = desc;
    return 1;
}

static int radiant_layout_view_child_count(View* view) {
    if (!view || !view->is_element()) return 0;
    DomElement* elem = view->as_element();
    int count = 0;
    for (DomNode* child = elem->first_child; child; child = child->next_sibling) {
        View* child_view = (View*)child;
        if (child_view && child_view->view_type != RDT_VIEW_NONE) count++;
    }
    return count;
}

static Item radiant_layout_view_children_item(View* view, int depth) {
    RadiantLayoutChildrenHost* host = (RadiantLayoutChildrenHost*)mem_calloc(
        1, sizeof(RadiantLayoutChildrenHost), MEM_CAT_EVAL);
    if (!host) return ItemNull;
    host->magic = RADIANT_LAYOUT_CHILDREN_MAGIC;
    host->pass_id = g_radiant_velmt_active_pass_id;
    host->view = view;
    host->depth = depth;
    Item result = varray_new(&radiant_layout_children_vtable, host, nullptr, nullptr);
    if (get_type_id(result) != LMD_TYPE_VARRAY) {
        radiant_layout_children_destroy(host);
        return ItemNull;
    }
    return result;
}

static Item radiant_layout_velmt_host_item(const RadiantVelmt* velmt) {
    return radiant_layout_velmt_host_item_depth(velmt, RADIANT_VELMT_CHILD_DEPTH);
}

static Item radiant_layout_parent_item(const CustomLayoutContext* context) {
    if (!radiant_host_api || !radiant_host_api->value || !context || !context->parent) return ItemNull;
    RadiantVelmt parent;
    memset(&parent, 0, sizeof(parent));
    parent.view = lam::up((View*)context->parent);
    parent.element = context->parent;
    parent.index = -1;
    parent.border_box.x = 0.0f;
    parent.border_box.y = 0.0f;
    parent.border_box.width = context->parent->width;
    parent.border_box.height = context->parent->height;
    if (context->parent) {
        BoxMetrics metrics = layout_box_metrics(context->parent);
        parent.margin.left = metrics.margin.left;
        parent.margin.right = metrics.margin.right;
        parent.margin.top = metrics.margin.top;
        parent.margin.bottom = metrics.margin.bottom;
        parent.border.left = metrics.border.left;
        parent.border.right = metrics.border.right;
        parent.border.top = metrics.border.top;
        parent.border.bottom = metrics.border.bottom;
        parent.padding.left = metrics.padding.left;
        parent.padding.right = metrics.padding.right;
        parent.padding.top = metrics.padding.top;
        parent.padding.bottom = metrics.padding.bottom;
    }
    return radiant_layout_velmt_host_item(&parent);
}

static Item radiant_layout_children_item(const CustomLayoutContext* context) {
    if (!context) return ItemNull;
    return radiant_layout_view_children_item((View*)context->parent,
                                              RADIANT_VELMT_CHILD_DEPTH);
}

static Item radiant_layout_context_item(const CustomLayoutContext* context) {
    if (!radiant_host_api || !radiant_host_api->value || !context) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> rooted_obj(roots, radiant_obj_new());
    radiant_rooted_obj_set(rooted_obj, "layout_name", radiant_string_item(context->layout_name));
    radiant_rooted_obj_set(rooted_obj, "available_width", radiant_float_item(context->available_width));
    radiant_rooted_obj_set(rooted_obj, "available_height", radiant_float_item(context->available_height));
    radiant_rooted_obj_set_optional_float(rooted_obj, "css_width", context->css_width);
    radiant_rooted_obj_set_optional_float(rooted_obj, "css_height", context->css_height);
    radiant_rooted_obj_set(rooted_obj, "child_available_width", radiant_float_item(context->child_available_width));
    radiant_rooted_obj_set(rooted_obj, "child_available_height", radiant_float_item(context->child_available_height));
    radiant_rooted_obj_set(rooted_obj, "child_available_width_definite",
        radiant_bool_item(context->child_available_width_definite));
    radiant_rooted_obj_set(rooted_obj, "child_available_height_definite",
        radiant_bool_item(context->child_available_height_definite));
    radiant_rooted_obj_set(rooted_obj, "child_available_width_source",
        radiant_string_item(context->child_available_width_source));
    radiant_rooted_obj_set(rooted_obj, "child_available_height_source",
        radiant_string_item(context->child_available_height_source));
    radiant_rooted_obj_set(rooted_obj, "direction", radiant_string_item(
        context->direction == CSS_VALUE_RTL ? "rtl" : "ltr"));
    radiant_rooted_obj_set(rooted_obj, "writing_mode", radiant_string_item(
        context->writing_mode ? context->writing_mode : "horizontal-tb"));
    radiant_rooted_obj_set(rooted_obj, "child_count", radiant_int_item(context->child_count));
    if (context->parent && context->parent->is_element()) {
        DomElement* element = context->parent->as_element();
        radiant_rooted_obj_set(rooted_obj, "element", (Item){.element = dom_element_to_element(element)});
        radiant_rooted_obj_set(rooted_obj, "font_size", radiant_float_item(
            element->font ? element->fontp()->font_size : 16.0f));
    }
    return rooted_obj.get();
}

static Heap* radiant_custom_layout_heap(const CustomLayoutContext* layout_context) {
    // generated paint belongs to the evaluator that ran the package layout
    Runtime* runtime = (layout_context && layout_context->parent)
        ? dom_document_loader_runtime(layout_context->parent->doc) : nullptr;
    if (runtime && runtime_heap(runtime)) return runtime_heap(runtime);
    return ::context ? ::context->heap : nullptr;
}

static bool radiant_custom_layout_parse_result(const CustomLayoutContext* context,
                                               Item result_item,
                                               CustomLayoutResult* result) {
    if (!context || !result) return false;
    Item width_item = radiant_obj_get(result_item, "width");
    float width = 0.0f;
    if (!radiant_item_to_float(width_item, &width)) {
        width_item = radiant_obj_get(result_item, "wd");
    }
    if (radiant_item_to_float(width_item, &width)) {
        result->width = width;
        result->has_width = true;
    }
    Item height_item = radiant_obj_get(result_item, "height");
    float height = 0.0f;
    if (!radiant_item_to_float(height_item, &height)) {
        height_item = radiant_obj_get(result_item, "hg");
    }
    if (radiant_item_to_float(height_item, &height)) {
        result->height = height;
        result->has_height = true;
    }
    Item baseline_item = radiant_obj_get(result_item, "baseline");
    float baseline = 0.0f;
    if (radiant_item_to_float(baseline_item, &baseline)) {
        result->baseline = baseline;
        result->has_baseline = true;
    }

    Item placements = radiant_obj_get(result_item, "placements");
    if (get_type_id(placements) != LMD_TYPE_ARRAY || !placements.array) {
        log_error("CUSTOM_LAYOUT_LAMBDA_RESULT: result.placements must be an array");
        return false;
    }

    bool ok = true;
    for (int i = 0; i < placements.array->length; i++) {
        Item placement = placements.array->items[i];
        Item index_item = radiant_obj_get(placement, "index");
        int child_index = -1;
        if (!radiant_item_to_index(index_item, &child_index)) {
            index_item = radiant_obj_get(placement, "child_index");
            radiant_item_to_index(index_item, &child_index);
        }
        if (child_index < 0) {
            Item child = radiant_obj_get(placement, "child");
            Item child_index_item = radiant_obj_get(child, "index");
            radiant_item_to_index(child_index_item, &child_index);
        }

        float x = 0.0f;
        float y = 0.0f;
        bool has_x = radiant_item_to_float(radiant_obj_get(placement, "x"), &x);
        bool has_y = radiant_item_to_float(radiant_obj_get(placement, "y"), &y);
        if (!has_x || !has_y || child_index < 0 || child_index >= context->child_count ||
            !custom_layout_result_place(result, child_index, x, y)) {
            log_error("CUSTOM_LAYOUT_LAMBDA_PLACEMENT: invalid placement at index %d", i);
            ok = false;
        } else {
            Item z_item = radiant_obj_get(placement, "z");
            int z = 0;
            if (radiant_item_to_int(z_item, &z)) {
                CustomLayoutPlacement* stored = &result->placements[result->placement_count - 1];
                stored->z = z;
                stored->has_z = true;
            }
        }
    }
    if (ok && !radiant_custom_layout_parse_paint_layers(context, result_item)) {
        ok = false;
    }
    return ok;
}

static bool lambda_radiant_package_layout_callback(const CustomLayoutContext* context,
                                     CustomLayoutResult* result,
                                     const char* package_module) {
    if (!context || !result || !package_module) return false;
    DomDocument* layout_doc = context->parent ? context->parent->doc : nullptr;
    Runtime* runtime = layout_document_package_runtime(layout_doc, package_module);
    // Importing the first package installs the native Radiant host API.
    if (!radiant_host_api || !radiant_host_api->script || !runtime || !runtime_heap(runtime)) return false;
    uint64_t previous_pass_id = g_radiant_velmt_active_pass_id;
    uint64_t pass_id = g_radiant_velmt_next_pass_id++;
    if (g_radiant_velmt_next_pass_id == 0) g_radiant_velmt_next_pass_id = 1;
    g_radiant_velmt_active_pass_id = pass_id;

    EvalContext* callback_context = runtime_get_eval_context(runtime);
    if (!callback_context) {
        g_radiant_velmt_active_pass_id = previous_pass_id;
        return false;
    }
    if (::context != callback_context) {
        // The document's own evaluator may hold the thread. Take it only
        // at a quiescent layout boundary (EO5v2), never under another
        // evaluator's live frames.
        if ((::context && ::context->execution_depth != 0) ||
                !radiant_eval_context_switch(callback_context)) {
            g_radiant_velmt_active_pass_id = previous_pass_id;
            log_error("CUSTOM_LAYOUT_LAMBDA_BUSY: layout='%s' needs the loader runtime",
                      context->layout_name);
            return false;
        }
    }
    callback_context->heap = runtime_heap(runtime);
    callback_context->name_pool = runtime_name_pool(runtime);
    callback_context->pool = runtime_heap(runtime)->pool;
    callback_context->type_info = type_info;
    // Retained callbacks borrow their Runtime-owned side stack rather
    // than fabricating an activation-local context.
    if (!lambda_side_stack_bind()) {
        g_radiant_velmt_active_pass_id = previous_pass_id;
        log_error("CUSTOM_LAYOUT_LAMBDA_SIDE_STACK: layout='%s'", context->layout_name);
        return false;
    }
    if (!eval_context_init(callback_context)) {
        g_radiant_velmt_active_pass_id = previous_pass_id;
        return false;
    }

    // Layout consumes callback values immediately and roots only the current
    // paint layers. A document arena would keep every superseded layer alive.
    struct LayoutResultScope {
        EvalContext* owner;
        Context* previous_input = input_context;
        Arena* previous_arena;
        bool previous_ui_mode;
        explicit LayoutResultScope(EvalContext* context)
            : owner(context), previous_arena(context->arena), previous_ui_mode(context->ui_mode) {
            input_context = nullptr;
            owner->arena = nullptr;
            owner->ui_mode = false;
        }
        ~LayoutResultScope() {
            owner->ui_mode = previous_ui_mode;
            owner->arena = previous_arena;
            input_context = previous_input;
        }
    } result_scope(callback_context);

    bool ok = false;
    {
        // A layout callback is reentrant in the document's active script call;
        // handing that EvalContext to a worker tears down the parent activation.
        RootFrame roots(4);
        Rooted<Item> rooted_parent(roots, radiant_layout_parent_item(context));
        Rooted<Item> rooted_children(roots, radiant_layout_children_item(context));
        Rooted<Item> rooted_layout_context(roots, radiant_layout_context_item(context));
        Rooted<Item> rooted_result(roots, ItemNull);
        Item callback_args[] = {
            rooted_parent.get(), rooted_children.get(), rooted_layout_context.get()};
        RuntimeExecutionScope execution_scope(callback_context);
        rooted_result.set(interp_call_package_export(runtime, package_module,
            "layout", callback_args, 3));
        if (get_type_id(rooted_result.get()) == LMD_TYPE_ERROR) {
            log_error("CUSTOM_LAYOUT_LAMBDA_EXCEPTION: layout='%s'", context->layout_name);
        } else {
            ok = radiant_custom_layout_parse_result(context, rooted_result.get(), result);
        }
    }
    // Retained callback diagnostics belong to the canonical document context
    // and are consumed at this host boundary.
    eval_context_set_last_error(callback_context, nullptr);
    g_radiant_velmt_active_pass_id = previous_pass_id;
    return ok;
}

static DomDocument* radiant_dom_document_from_node(DomNode* node) {
    DomNode* current = node;
    while (current) {
        if (current->is_element()) {
            DomElement* elem = current->as_element();
            if (elem && elem->doc) return elem->doc;
        }
        current = current->parent;
    }
    return nullptr;
}

static DomNode* radiant_dom_node_from_item(Item node_item, const char* func_name) {
    DomNode* node = (DomNode*)radiant_dom_unwrap_node(node_item);
    if (!node) {
        log_error("JUBE_RADIANT_%s: expected DOM node wrapper", func_name);
    }
    return node;
}

static DomElement* radiant_dom_element_from_item(Item node_item, const char* func_name) {
    DomNode* node = radiant_dom_node_from_item(node_item, func_name);
    if (!node) return nullptr;
    if (!node->is_element()) {
        log_error("JUBE_RADIANT_%s: expected DOM element wrapper", func_name);
        return nullptr;
    }
    return node->as_element();
}

static DomDocument* radiant_load_html_source(const char* html_source, int viewport_width,
                                             int viewport_height, const char* func_name) {
    if (!html_source || !html_source[0]) {
        log_error("JUBE_RADIANT_%s: missing HTML source", func_name);
        return nullptr;
    }

    DomDocument* doc = load_html_source_doc(html_source, viewport_width, viewport_height);
    if (!doc) log_error("JUBE_RADIANT_%s: failed to load in-memory HTML", func_name);
    return doc;
}

static DomDocument* radiant_load_html_document(const char* path, const char* func_name) {
    if (!path || !path[0]) {
        log_error("JUBE_RADIANT_%s: missing HTML path", func_name);
        return nullptr;
    }

    Url* cwd = get_current_dir();
    Url* html_url = parse_url(cwd, path);
    if (cwd) url_destroy(cwd);

    Pool* doc_pool = mem_pool_create(NULL, MEM_ROLE_LAYOUT, "radiant.document");
    if (!html_url || !doc_pool) {
        log_error("JUBE_RADIANT_%s: failed to create document inputs for '%s'", func_name, path);
        if (html_url) url_destroy(html_url);
        if (doc_pool) pool_destroy(doc_pool);
        return nullptr;
    }

    DomDocument* doc = load_lambda_html_doc(html_url, NULL, 800, 600, doc_pool,
                                            nullptr, false, false);
    if (!doc) {
        log_error("JUBE_RADIANT_%s: failed to load HTML document '%s'", func_name, path);
        url_destroy(html_url);
        pool_destroy(doc_pool);
        return nullptr;
    }
    if (!doc->root) {
        log_error("JUBE_RADIANT_%s: document '%s' has no root element", func_name, path);
        free_document(doc);
        return nullptr;
    }
    // loaded documents outlive weak wrappers and belong to the calling evaluator.
    if (!radiant_host_api || !radiant_host_api->dom_catalog->retain_owned_document(doc)) {
        log_error("JUBE_RADIANT_%s: failed to retain document '%s'", func_name, path);
        free_document(doc);
        return nullptr;
    }
    return doc;
}

static void radiant_layout_resource_destroy(DomDocumentResourceData* data) {
    RadiantLayoutResource* resource = (RadiantLayoutResource*)data;
    if (!resource) return;
    // The document destroys resources after its view tree; detaching prevents
    // UiContext cleanup from recursively taking ownership of the same document.
    resource->ui_context.document = nullptr;
    ui_context_cleanup(&resource->ui_context);
    mem_free(resource);
}

static RadiantLayoutResource* radiant_layout_resource_for_document(
    DomDocument* doc, const char* func_name) {
    if (!doc) return nullptr;
    for (DomDocumentResource* entry = doc->resources; entry; entry = entry->next) {
        if (entry->destroy == radiant_layout_resource_destroy) {
            return (RadiantLayoutResource*)entry->data;
        }
    }

    RadiantLayoutResource* resource = (RadiantLayoutResource*)mem_calloc(
        1, sizeof(RadiantLayoutResource), MEM_CAT_LAYOUT);
    if (!resource) return nullptr;
    if (ui_context_init(&resource->ui_context, true, 1.0f) != 0) {
        log_error("JUBE_RADIANT_%s: failed to initialize retained UI context", func_name);
        mem_free(resource);
        return nullptr;
    }
    if (!dom_document_add_resource(doc, resource, radiant_layout_resource_destroy)) {
        resource->ui_context.document = nullptr;
        ui_context_cleanup(&resource->ui_context);
        mem_free(resource);
        return nullptr;
    }
    return resource;
}

static bool radiant_layout_document(DomDocument* doc, UiContext* uicon,
                                    int viewport_width, int viewport_height,
                                    const char* func_name) {
    if (!doc || !uicon) return false;

    ui_context_create_surface(uicon, viewport_width, viewport_height);
    uicon->window_width = viewport_width;
    uicon->window_height = viewport_height;
    // layout consumes the logical viewport, independently of surface/window size.
    uicon->viewport_width = viewport_width;
    uicon->viewport_height = viewport_height;
    uicon->document = lam::up(doc);
    process_document_font_faces(uicon, doc);
    // custom layout callbacks run only during an explicit layout pass; geometry
    // reads cannot substitute for this lifecycle boundary.
    // A retained document already owns its ViewTree shell; treating another
    // pass as initial layout overwrites that shell and leaks its layout pool.
    layout_html_doc(uicon, doc, doc->view_tree != nullptr);
    return doc->view_tree && doc->view_tree->root;
}

RADIANT_C_API Item fn_radiant_load(Item path_item) {
    DomDocument* doc = radiant_load_html_document(fn_to_cstr(path_item), "LOAD");
    if (!doc || !doc->root) return ItemNull;
    // The POC exposes the document through its root wrapper until document
    // wrappers become a first-class native type in the VMap phase.
    return radiant_dom_wrap_node(doc->root);
}

// The strong half of the document-loading seam (dom.h, ESO80). It answers a
// document pointer and nothing more: no wrapping, no host API, so it works
// under `import dom` alone, before any radiant module init has run.
// The engine half of the binding seam (dom.h): make the module's host API
// usable even when only `dom` was imported. Idempotent, and never overrides a
// binding the radiant module's own init already made.
extern "C" void dom_engine_bind_host(const void* host_api) {
    if (!radiant_host_api && host_api) {
        radiant_host_api = (const JubeHostAPI*)host_api;
    }
}

extern "C" void* dom_engine_load_document_native(const char* path) {
    DomDocument* doc = radiant_load_html_document(path, "DOM_LOAD");
    return (doc && doc->root) ? (void*)doc : nullptr;
}

RADIANT_C_API Item fn_radiant_root(Item doc_item) {
    DomNode* node = radiant_dom_node_from_item(doc_item, "ROOT");
    if (!node) return ItemNull;
    DomDocument* doc = radiant_dom_document_from_node(node);
    if (!doc || !doc->root) {
        log_error("JUBE_RADIANT_ROOT: DOM node has no owning root document");
        return ItemNull;
    }
    return radiant_dom_wrap_node(doc->root);
}

// ES30's traversal surface is deliberately element-only. Text/comment nodes
// remain invisible to policy, while every returned wrapper still goes through
// the canonical bridge and its generation check.
RADIANT_C_API Item fn_radiant_document_root(Item node_item) {
    DomNode* node = radiant_dom_node_from_item(node_item, "DOCUMENT_ROOT");
    if (!node) return ItemNull;
    DomDocument* doc = radiant_dom_document_from_node(node);
    return doc && doc->root ? radiant_dom_wrap_node(doc->root) : ItemNull;
}

// ESO83/ES38: these three used to walk DomNode links themselves, which made the
// waist see a *different tree* than script does -- the raw links expose
// generated pseudo-nodes and anonymous table wrappers that the DOM core skips
// (dom_visible_child). Both realms are script, so both must see the
// script-visible tree; delegating to the core's property entry is what makes
// that one traversal rather than two that quietly disagree. The call crosses
// the ES34 seam, exactly as `closest` does below.
RADIANT_C_API Item fn_radiant_first_element_child(Item node_item) {
    return radiant_dom_get_property(node_item, radiant_string_item("firstElementChild"));
}

RADIANT_C_API Item fn_radiant_next_element_sibling(Item node_item) {
    return radiant_dom_get_property(node_item, radiant_string_item("nextElementSibling"));
}

// ES30: native answers only layout-coupled focus eligibility. The returned
// snapshot preserves DOM order; focus.ls owns HTML's tabindex ordering.
RADIANT_C_API Item fn_radiant_focus_candidates(Item root_item) {
    DomElement* root = radiant_dom_element_from_item(root_item, "FOCUS_CANDIDATES");
    if (!root) return radiant_array_new_item(0);

    ArrayList* candidates = arraylist_new(16);
    if (!candidates) return ItemNull;
    focus_collect_candidates((View*)root, candidates, false);

    RootFrame roots(2);
    Rooted<Item> result(roots, radiant_array_new_item(candidates->length));
    Rooted<Item> candidate(roots, ItemNull);
    for (int i = 0; i < candidates->length; i++) {
        View* view = static_cast<View*>(candidates->data[i]);
        candidate.set(radiant_obj_new());
        radiant_rooted_obj_set(candidate, "node",
                               radiant_dom_wrap_node((DomElement*)view));
        int tab_index = focus_tab_index(view);
        radiant_rooted_obj_set(candidate, "tab_index", radiant_int_item(tab_index));
        radiant_rooted_obj_set(candidate, "order", radiant_int_item(i));
        radiant_rooted_obj_set(candidate, "sequential",
                               radiant_bool_item(is_view_focusable(view)));
        radiant_array_push_item(result.get(), candidate.get());
    }
    arraylist_free(candidates);
    return result.get();
}

RADIANT_C_API Item fn_radiant_focused(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "FOCUSED");
    DocState* state = elem && elem->doc ? (DocState*)elem->doc->state : nullptr;
    return radiant_bool_item(state && focus_get(state) == (View*)elem);
}

RADIANT_C_API Item fn_radiant_focus_set(Item node_item, Item from_keyboard_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "FOCUS_SET");
    DocState* state = elem && elem->doc ? (DocState*)elem->doc->state : nullptr;
    // The native transition revalidates its target. Both checks see the same
    // pending author writes and can share a cascade until focus is committed.
    CssomCascadeQueryScope cascade;
    if (!state || !is_view_programmatically_focusable((View*)elem)) {
        return radiant_bool_item(false);
    }
    // explicit focus includes negative tabindex targets used by roving widgets.
    focus_set_programmatic(state, (View*)elem, is_truthy(from_keyboard_item));
    return radiant_bool_item(true);
}

RADIANT_C_API Item fn_radiant_clear_editing_focus(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "CLEAR_EDITING_FOCUS");
    DocState* state = elem && elem->doc ? (DocState*)elem->doc->state : nullptr;
    if (!state) return radiant_bool_item(false);

    // A mode transition may leave its synthetic host selected, but it must not
    // retain that host as a future keyboard-input fallback (D10.2.1).
    if (focus_get(state) == (View*)elem) {
        focus_clear_preserve_selection(state);
    }
    if (state->editing.has_active_surface &&
        state->editing.active_surface.owner == elem) {
        editing_interaction_set_active_surface(state, nullptr);
    }
    return radiant_bool_item(true);
}

// Mouse policy chooses the focus target in Lambda, but the state-machine
// transition must run after that behavior hook returns so focus/blur ordering
// remains at the originating mousedown boundary.
RADIANT_C_API Item fn_radiant_mouse_focus(Item node_item) {
    DomElement* elem = nullptr;
    if (!radiant_item_is_missing(node_item)) {
        elem = radiant_dom_element_from_item(node_item, "MOUSE_FOCUS");
        if (!elem || !is_view_programmatically_focusable((View*)elem)) {
            return radiant_bool_item(false);
        }
    }
    radiant_mouse_focus_request((View*)elem);
    return radiant_bool_item(true);
}

RADIANT_C_API Item fn_radiant_scroll_into_view(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "SCROLL_INTO_VIEW");
    if (!elem) return radiant_bool_item(false);
    dom_scroll_into_view_bridge(elem);
    return radiant_bool_item(true);
}

RADIANT_C_API Item fn_radiant_embedding_element(Item node_item) {
    DomNode* node = radiant_dom_node_from_item(node_item, "EMBEDDING_ELEMENT");
    if (!node) return ItemNull;
    DomDocument* doc = radiant_dom_document_from_node(node);
    DomElement* iframe = dom_document_embedding_element(doc);
    return iframe ? radiant_dom_wrap_node(iframe) : ItemNull;
}

RADIANT_C_API Item fn_radiant_embedded_document_root(Item iframe_item) {
    DomElement* iframe = radiant_dom_element_from_item(iframe_item,
                                                        "EMBEDDED_DOCUMENT_ROOT");
    if (!view_is_document_frame(iframe) || !iframe->embed ||
        !iframe->embedp()->doc || !iframe->embedp()->doc->root) {
        return ItemNull;
    }
    return radiant_dom_wrap_node(iframe->embedp()->doc->root);
}

RADIANT_C_API Item fn_radiant_attr(Item node_item, Item name_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "ATTR");
    const char* name = fn_to_cstr(name_item);
    if (!elem || !name || !name[0]) return ItemNull;
    return radiant_string_item(elem->get_attribute(name));
}

RADIANT_C_API Item fn_radiant_set_attr(Item node_item, Item name_item, Item value_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "SET_ATTR");
    const char* name = fn_to_cstr(name_item);
    const char* value = fn_to_cstr(value_item);
    if (!elem || !name || !name[0]) return ItemNull;
    // A null value removes the attribute. ARIA needs both halves of that: some
    // mirrors are present-or-absent (aria-disabled), while aria-invalid is
    // deliberately written "false" rather than removed, because assistive tech
    // reads an explicit false as "validation ran and this control is OK" (F7).
    //
    // Ask the Item, not the C string: fn_to_cstr maps every non-text Item —
    // null included — to "", never to nullptr, so `!value` was unreachable and
    // a clear wrote an empty attribute instead of removing one. Silent because
    // the common case is clearing an attribute that is already absent, which
    // aria.ls's set_if_changed elides before reaching here; it only showed on a
    // real present -> absent transition.
    if (radiant_item_is_missing(value_item)) {
        Item args1[1] = {name_item};
        radiant_dom_element_operation(node_item, JUBE_DOM_REMOVE_ATTRIBUTE, args1, 1);
        return node_item;
    }
    // Attribute writes from Lambda must share JS DOM side effects such as
    // event-attribute compilation, selection refresh, and mutation notices.
    Item args[2] = {name_item, value_item};
    radiant_dom_element_operation(node_item, JUBE_DOM_SET_ATTRIBUTE, args, 2);
    return node_item;
}

// ---------------------------------------------------------------------------
// Interaction-state primitives (vibe/Lambda_Design_DOM_State.md ES4/ES6).
// Behavior templates read and write canonical engine state through these; the
// storage itself stays native so layout, paint, and the CSS selector matcher
// keep reading it directly.
// ---------------------------------------------------------------------------

// Lambda spells state names in snake_case; the engine interns CSS pseudo-class
// spellings. `read_only` marks the hot states the native transition code owns —
// hover/active/focus change per pointer move, so script may observe but not
// drive them (the hot-path guard would otherwise be meaningless).
// Engine-backed state is mostly boolean pseudo-class state, but a few names
// carry a payload (ES4). `value` is text: the HTML attribute is its default and
// the live buffer answers once the control has one, exactly as `checked` falls
// back to the `checked` attribute until a ViewState bit exists.
// `selected` is a third kind because its owner is the DOM node, not the state
// store: `option.selected`, `select.value`, `selectedOptions`, `:selected`, the
// listbox painter and form submission all read one native selectedness bit
// (F21). Routing this name to a ViewState bit gave a second answer that only
// the state store could see, and nothing ever wrote it.
typedef enum RadiantStateKind {
    RSTATE_BOOL = 0, RSTATE_TEXT, RSTATE_OPTION_SELECTED
} RadiantStateKind;

static const struct {
    const char* lambda_name;
    const char* state_name;
    // Read-only covers two kinds of name: the hot ones a handler must never
    // drive (hover/active/focus…), and the *derived* ones — required, optional,
    // readonly — which are pure functions of the markup since the reflection
    // pass retired (F3b/ES16). A write to a derived name is a category error:
    // it would route to form_control_set_*, mutating the control instead of
    // recording a verdict. Changing one means changing the attribute (ESO36).
    bool read_only;
    uint32_t pseudo_flag;   // 0 when the name drives no CSS pseudo-class
    RadiantStateKind kind;
} RADIANT_STATE_NAME_MAP[] = {
    {"hover",             STATE_HOVER,          true,  PSEUDO_STATE_HOVER, RSTATE_BOOL},
    {"active",            STATE_ACTIVE,         true,  PSEUDO_STATE_ACTIVE, RSTATE_BOOL},
    {"focus",             STATE_FOCUS,          true,  PSEUDO_STATE_FOCUS, RSTATE_BOOL},
    {"focus_within",      STATE_FOCUS_WITHIN,   true,  0, RSTATE_BOOL},
    {"focus_visible",     STATE_FOCUS_VISIBLE,  true,  0, RSTATE_BOOL},
    {"visited",           STATE_VISITED,        false, PSEUDO_STATE_VISITED, RSTATE_BOOL},
    {"link",              STATE_LINK,           false, PSEUDO_STATE_LINK, RSTATE_BOOL},
    {"checked",           STATE_CHECKED,        false, PSEUDO_STATE_CHECKED, RSTATE_BOOL},
    {"indeterminate",     STATE_INDETERMINATE,  false, PSEUDO_STATE_INDETERMINATE, RSTATE_BOOL},
    {"disabled",          STATE_DISABLED,       false, PSEUDO_STATE_DISABLED, RSTATE_BOOL},
    {"enabled",           STATE_ENABLED,        false, PSEUDO_STATE_ENABLED, RSTATE_BOOL},
    {"readonly",          STATE_READONLY,       true,  PSEUDO_STATE_READ_ONLY, RSTATE_BOOL},
    {"valid",             STATE_VALID,          false, PSEUDO_STATE_VALID, RSTATE_BOOL},
    {"invalid",           STATE_INVALID,        false, PSEUDO_STATE_INVALID, RSTATE_BOOL},
    {"required",          STATE_REQUIRED,       true,  PSEUDO_STATE_REQUIRED, RSTATE_BOOL},
    {"optional",          STATE_OPTIONAL,       true,  PSEUDO_STATE_OPTIONAL, RSTATE_BOOL},
    {"placeholder_shown", STATE_PLACEHOLDER,    false, 0, RSTATE_BOOL},
    {"selected",          STATE_SELECTED,       false, PSEUDO_STATE_SELECTED, RSTATE_OPTION_SELECTED},
    // text-valued: no interned pseudo name and no pseudo-class of its own
    {"value",             "value",              false, 0, RSTATE_TEXT},
};

static const char* radiant_state_name_lookup(const char* lambda_name, bool* out_read_only,
                                            uint32_t* out_pseudo_flag = nullptr,
                                            RadiantStateKind* out_kind = nullptr) {
    if (!lambda_name) return nullptr;
    for (size_t i = 0; i < sizeof(RADIANT_STATE_NAME_MAP) / sizeof(RADIANT_STATE_NAME_MAP[0]); i++) {
        if (strcmp(RADIANT_STATE_NAME_MAP[i].lambda_name, lambda_name) == 0) {
            if (out_read_only) *out_read_only = RADIANT_STATE_NAME_MAP[i].read_only;
            if (out_pseudo_flag) *out_pseudo_flag = RADIANT_STATE_NAME_MAP[i].pseudo_flag;
            if (out_kind) *out_kind = RADIANT_STATE_NAME_MAP[i].kind;
            return RADIANT_STATE_NAME_MAP[i].state_name;
        }
    }
    return nullptr;
}

// Resolve the element and its document's state store in one step; every state
// primitive needs both and must fail the same way when either is missing.
static DocState* radiant_state_for_element(Item node_item, const char* op,
                                           DomElement** out_elem) {
    DomElement* elem = radiant_dom_element_from_item(node_item, op);
    if (!elem) return nullptr;
    DomDocument* doc = radiant_dom_document_from_node((DomNode*)elem);
    if (!doc) {
        log_error("JUBE_RADIANT_%s: element has no owning document", op);
        return nullptr;
    }
    // The store is created lazily — a headless `radiant.load()` document has
    // none until something asks for state, so ensure rather than require it.
    DocState* state = radiant_document_ensure_state(doc, op);
    if (!state) {
        log_error("JUBE_RADIANT_%s: could not open document state store", op);
        return nullptr;
    }
    if (out_elem) *out_elem = elem;
    return state;
}

static const char* radiant_input_current_value(DomElement* elem);

RADIANT_C_API Item fn_radiant_get_state(Item node_item, Item name_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "GET_STATE", &elem);
    const char* name = fn_to_cstr(name_item);
    if (!state || !name) return ItemNull;
    RadiantStateKind kind = RSTATE_BOOL;
    const char* interned = radiant_state_name_lookup(name, nullptr, nullptr, &kind);
    if (!interned) {
        log_error("JUBE_RADIANT_GET_STATE: unknown state name '%s'", name);
        return ItemNull;
    }
    if (kind == RSTATE_TEXT) {
        // Select values derive from option selectedness, not the text buffer.
        if (elem->tag_name() && str_icmp_cstr(elem->tag_name(), "select") == 0)
            return radiant_host_api->dom_catalog->select_value_bridge(elem);
        // range/number values live outside the text buffer; use the same live
        // projection as DOM .value instead of exposing the default attribute.
        if (elem->tag_name() && (str_icmp_cstr(elem->tag_name(), "input") == 0 ||
                              str_icmp_cstr(elem->tag_name(), "textarea") == 0)) {
            return radiant_string_item(radiant_input_current_value(elem));
        }
        FormControlProp* f = elem->form_control();
        if (f && f->current_value) return radiant_string_item(f->current_value);
        const char* attr = elem->get_attribute("value");
        return radiant_string_item(attr ? attr : "");
    }
    if (kind == RSTATE_OPTION_SELECTED) {
        return (Item){.item = b2it(dom_option_is_selected(elem) ? 1 : 0)};
    }
    return (Item){.item = b2it(state_get_bool(state, elem, interned) ? 1 : 0)};
}

// HTML's `selectedIndex` is a *derivation*: the index of the first selected
// option, or -1. The DOM setter keeps it in step for a single-selection select
// through "ask for a reset", but that algorithm returns immediately for a
// `multiple` select — so without this the painter and `dom.selected_index`
// would keep whatever index the last single-selection write left behind.
static void radiant_option_selection_changed(DomElement* option, DocState* state) {
    // The owner is the nearest select ancestor: an option may sit directly in
    // the select or one level down inside an <optgroup>.
    DomElement* select = nullptr;
    for (DomNode* node = option ? option->parent : nullptr; node; node = node->parent) {
        if (!node->is_element()) continue;
        DomElement* ancestor = node->as_element();
        if (ancestor->tag_name() && str_icmp_cstr(ancestor->tag_name(), "select") == 0) {
            select = ancestor;
            break;
        }
        if (ancestor->tag_name() && str_icmp_cstr(ancestor->tag_name(), "optgroup") != 0) break;
    }
    if (!select || !state) return;
    int index = -1, i = 0;
    for (DomElement* opt = dom_select_next_option(select, nullptr); opt;
         opt = dom_select_next_option(select, opt), i++) {
        if (dom_option_is_selected(opt)) { index = i; break; }
    }
    form_control_set_selected_index(state, (View*)select, index);
    // Selectedness is painted, so the row highlight has to be scheduled here;
    // the state write above only reports a change when the index moved, and a
    // multiple-select toggle very often leaves the first selected index alone.
    doc_state_request_repaint(state);
}

static bool radiant_input_commit_value(DomElement* elem, DocState* state, const char* value);

RADIANT_C_API Item fn_radiant_set_state(Item node_item, Item name_item, Item value_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "SET_STATE", &elem);
    const char* name = fn_to_cstr(name_item);
    if (!state || !name) return (Item){.item = b2it(0)};
    bool read_only = false;
    uint32_t pseudo_flag = 0;
    RadiantStateKind kind = RSTATE_BOOL;
    const char* interned = radiant_state_name_lookup(name, &read_only, &pseudo_flag, &kind);
    if (!interned) {
        log_error("JUBE_RADIANT_SET_STATE: unknown state name '%s'", name);
        return (Item){.item = b2it(0)};
    }
    if (read_only) {
        log_error("JUBE_RADIANT_SET_STATE: '%s' is engine-owned and read-only", name);
        return (Item){.item = b2it(0)};
    }
    // state_set_bool routes each name to its canonical home — packed ViewState
    // bits, the form-control writers, or the generic state map — and schedules
    // the pseudo-class restyle, so script never bypasses that bookkeeping.
    if (kind == RSTATE_TEXT) {
        // Numeric inputs share a live-value store with their text buffer and IDL value.
        FormControlProp* control = elem->form_control();
        char normalized_type[32];
        const char* input_type = radiant_input_type_normalize(elem->get_attribute("type"), normalized_type, sizeof(normalized_type));
        if (control && (control->control_type == FORM_CONTROL_RANGE ||
            (elem->tag_name() && !str_icmp_cstr(elem->tag_name(), "input") && !strcmp(input_type, "number")))) {
            const char* text = fn_to_cstr(value_item);
            return (Item){.item = b2it(radiant_input_commit_value(elem, state, text ? text : "") ? 1 : 0)};
        }
        // tc_set_value is the canonical writer: it replaces the buffer, collapses
        // the selection, refreshes placeholder state and mirrors the legacy
        // pointer the renderer reads. Script must not poke the buffer directly.
        if (!tc_is_text_control(elem)) {
            log_error("JUBE_RADIANT_SET_STATE: '%s' is only defined on text controls", name);
            return (Item){.item = b2it(0)};
        }
        const char* text = fn_to_cstr(value_item);
        if (!text) text = "";
        tc_set_value(elem, text, strlen(text));
        return (Item){.item = b2it(1)};
    }
    if (kind == RSTATE_OPTION_SELECTED) {
        if (!elem->tag_name() || str_icmp_cstr(elem->tag_name(), "option") != 0) {
            log_error("JUBE_RADIANT_SET_STATE: 'selected' is only defined on <option>");
            return (Item){.item = b2it(0)};
        }
        bool select_it = is_truthy(value_item);
        if (dom_option_is_selected(elem) == select_it) return (Item){.item = b2it(1)};
        // The DOM setter owns the whole transition: it marks the option dirty,
        // applies HTML's single-selection exclusivity for a non-multiple select,
        // runs "ask for a reset", and refreshes the cached selectedOptions.
        dom_set_option_selected(elem, select_it);
        radiant_sync_pseudo_state((View*)elem, PSEUDO_STATE_SELECTED, select_it);
        radiant_option_selection_changed(elem, state);
        return (Item){.item = b2it(1)};
    }
    bool want = is_truthy(value_item);
    // Only a real change is worth a restyle. The native writers return early
    // when the value is unchanged, and validation re-runs on every keystroke,
    // so syncing unconditionally would schedule a reflow per keypress.
    // A first write counts as a change even when it equals the default: the
    // cascade has never seen this bit, so nothing has matched on it yet (ESO32).
    bool first_write = state_get(state, elem, interned).item == ItemNull.item;
    bool changed = first_write || state_get_bool(state, elem, interned) != want;
    state_set_bool(state, elem, interned, want);
    // the canonical bit is written; CSS only sees it once the pseudo-class
    // cascade re-runs, which the native writers schedule at each call site
    if (changed && pseudo_flag) radiant_sync_pseudo_state((View*)elem, pseudo_flag, want);
    // Report what actually happened, not merely that a writer was called: a
    // form-state write is a no-op until layout has built the control's
    // FormControlProp, and a silent false success would hide that.
    bool got = state_get_bool(state, elem, interned);
    if (got != want) {
        log_error("JUBE_RADIANT_SET_STATE: '%s' did not take on <%s> (control state needs layout?)",
                  name, elem->tag_name() ? elem->tag_name() : "?");
    }
    return (Item){.item = b2it(got == want ? 1 : 0)};
}

extern "C" bool radiant_dispatch_event_from_script(void* dom_node, const char* event_name);

RADIANT_C_API Item fn_radiant_dispatch(Item node_item, Item name_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "DISPATCH");
    const char* name = fn_to_cstr(name_item);
    if (!elem || !name || !name[0]) return (Item){.item = b2it(0)};
    bool ok = radiant_dispatch_event_from_script((void*)elem, name);
    return (Item){.item = b2it(ok ? 1 : 0)};
}

// Walk a subtree collecting radio controls that share `name`. The tree walk is
// mechanism and stays native; which peers to clear, and when, is the behavior
// template's policy (ES6).
// One document-order walk for every "elements in this scope sharing that
// control name" question. Radio exclusivity and details exclusivity differ only
// in which elements qualify, how far the scope reaches, and whether the subject
// counts itself — so the walk and its count-then-fill pass are parameterised
// rather than copied into a second near-identical collector.
typedef bool (*RadiantNamedPeerMatch)(DomElement* elem, const char* name);

static bool radiant_tag_ieq(const char* tag, const char* lower, const char* upper) {
    return tag && (strcmp(tag, lower) == 0 || strcmp(tag, upper) == 0);
}

static bool radiant_named_peer_is_radio(DomElement* elem, const char* name) {
    if (!radiant_tag_ieq(elem->tag_name(), "input", "INPUT")) return false;
    const char* type = elem->get_attribute("type");
    const char* peer = elem->get_attribute("name");
    return type && strcmp(type, "radio") == 0 && peer && strcmp(peer, name) == 0;
}

static bool radiant_named_peer_is_details(DomElement* elem, const char* name) {
    if (!radiant_tag_ieq(elem->tag_name(), "details", "DETAILS")) return false;
    const char* peer = elem->get_attribute("name");
    return peer && strcmp(peer, name) == 0;
}

static void radiant_collect_named_peers(DomNode* node, const char* name,
                                        RadiantNamedPeerMatch match, DomElement* skip,
                                        Item out_array, int* count, bool count_only) {
    for (DomNode* n = node; n; n = n->next_sibling) {
        if (n->node_type == DOM_NODE_ELEMENT) {
            DomElement* elem = n->as_element();
            if (!elem) continue;
            if (elem != skip && match(elem, name)) {
                if (count_only) { (*count)++; }
                else { radiant_array_push_item(out_array, radiant_dom_wrap_node(elem)); }
            }
            radiant_collect_named_peers(elem->first_child, name, match, skip,
                                        out_array, count, count_only);
        }
    }
}

// Sized in one pass, filled in a second: the array is allocated exactly and the
// GC root is held across the fill, which is why this is not a single push loop.
static Item radiant_named_peer_array(DomNode* scope, const char* name,
                                     RadiantNamedPeerMatch match, DomElement* skip) {
    if (!scope) return radiant_array_new_item(0);
    int count = 0;
    radiant_collect_named_peers(scope, name, match, skip, ItemNull, &count, true);
    RootFrame roots(1);
    Rooted<Item> rooted(roots, radiant_array_new_item(count));
    int unused = 0;
    radiant_collect_named_peers(scope, name, match, skip, rooted.get(), &unused, false);
    return rooted.get();
}

// Root to search from: the owning <form> when there is one, else the document.
static DomNode* radiant_radio_scope(DomElement* elem) {
    for (DomNode* n = (DomNode*)elem; n; n = n->parent) {
        if (n->node_type != DOM_NODE_ELEMENT) continue;
        DomElement* e = n->as_element();
        if (!e) continue;
        const char* tag = e->tag_name();
        if (tag && (strcmp(tag, "FORM") == 0 || strcmp(tag, "form") == 0)) return n;
    }
    DomDocument* doc = radiant_dom_document_from_node((DomNode*)elem);
    return doc ? (DomNode*)doc->root : nullptr;
}

RADIANT_C_API Item fn_radiant_form_of(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "FORM_OF");
    if (!elem) return ItemNull;
    for (DomNode* n = (DomNode*)elem; n; n = n->parent) {
        if (n->node_type != DOM_NODE_ELEMENT) continue;
        DomElement* e = n->as_element();
        if (!e) continue;
        const char* tag = e->tag_name();
        if (tag && (strcmp(tag, "FORM") == 0 || strcmp(tag, "form") == 0)) {
            return radiant_dom_wrap_node(e);
        }
    }
    return ItemNull;
}

// Presence, not value. An HTML boolean attribute (`open`, `disabled`, `checked`
// in markup) is written with an empty value, and `get_attribute` answers null
// for it — so `attr(node, name) != null` reports *absent* for exactly the
// attributes whose whole meaning is presence. This is the read half of the
// removal half `set_attr` already has (F7), and the same split the DOM draws
// between getAttribute and hasAttribute.
RADIANT_C_API Item fn_radiant_has_attr(Item node_item, Item name_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "HAS_ATTR");
    const char* name = fn_to_cstr(name_item);
    if (!elem || !name || !name[0]) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(elem->has_attribute(name) ? 1 : 0)};
}

// Tree navigation at the waist. `form_of` already answers the one specialised
// case ("nearest ancestor <form>"); templates need the general shape too — a
// <summary> must reach its <details>. These cannot be read off `~` directly:
// a wrapped element carries the `html_element` interface, whose member table
// has no dom_node traversal members, and the free-function form is what the
// rest of the package already speaks (`attr`, `get_state`, `radio_group`).
// `closest` delegates to JUBE_DOM_CLOSEST rather than re-walking with its own
// selector matcher, so there is exactly one implementation of the search.
RADIANT_C_API Item fn_radiant_parent(Item node_item) {
    // parentElement semantics -- a non-element parent (the document) answers
    // null -- are the core's too, so the name selects them rather than
    // restating them here.
    return radiant_dom_get_property(node_item, radiant_string_item("parentElement"));
}

RADIANT_C_API Item fn_radiant_closest(Item node_item, Item selector_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "CLOSEST");
    const char* selector = fn_to_cstr(selector_item);
    if (!elem || !selector || !selector[0]) return ItemNull;
    Item args[1] = {selector_item};
    return radiant_dom_element_operation(node_item, JUBE_DOM_CLOSEST, args, 1);
}

static void* radiant_optional_dom_element(Item node_item) {
    if (radiant_item_is_missing(node_item)) return nullptr;
    DomNode* node = (DomNode*)radiant_dom_unwrap_node(node_item);
    return node && node->is_element() ? (void*)node : nullptr;
}

// F4: form-data construction remains a native tree walk, but the package gets
// the resulting entry list and owns serialization/order decisions.
RADIANT_C_API Item fn_radiant_form_entries(Item form_item, Item submitter_item) {
    DomElement* form = radiant_dom_element_from_item(form_item, "FORM_ENTRIES");
    if (!form || !form->tag_name() || str_icmp_cstr(form->tag_name(), "form") != 0) {
        return ItemNull;
    }
    return js_formdata_collect_form_entries(
        (void*)form, radiant_optional_dom_element(submitter_item));
}

RADIANT_C_API Item fn_radiant_form_url(Item form_item) {
    DomElement* form = radiant_dom_element_from_item(form_item, "FORM_URL");
    if (!form || !form->doc || !form->doc->url) return radiant_string_item("");
    return radiant_string_item(url_get_href(form->doc->url));
}

RADIANT_C_API Item fn_radiant_form_encode(Item value_item) {
    const char* value = fn_to_cstr(value_item);
    if (!value) value = "";
    size_t value_len = strlen(value);
    size_t encoded_len = url_encode_measure(value, value_len, URL_KEEP_FORM,
                                            true, nullptr);
    char* encoded = (char*)mem_alloc(encoded_len + 1, MEM_CAT_TEMP);
    if (!encoded) return ItemNull;
    url_encode_write(value, value_len, URL_KEEP_FORM, true, encoded);
    encoded[encoded_len] = '\0';
    Item result = radiant_string_item_n(encoded, encoded_len);
    mem_free(encoded);
    return result;
}

RADIANT_C_API Item fn_radiant_submit_event(Item form_item, Item submitter_item) {
    DomElement* form = radiant_dom_element_from_item(form_item, "SUBMIT_EVENT");
    if (!form || !form->tag_name() || str_icmp_cstr(form->tag_name(), "form") != 0) {
        return radiant_bool_item(false);
    }
    return radiant_bool_item(radiant_dispatch_submit_event_from_script(
        (void*)form, radiant_optional_dom_element(submitter_item)));
}

static bool radiant_is_constraint_control(DomElement* elem) {
    if (!elem || !elem->tag_name()) return false;
    return str_icmp_cstr(elem->tag_name(), "input") == 0 ||
           str_icmp_cstr(elem->tag_name(), "select") == 0 ||
           str_icmp_cstr(elem->tag_name(), "textarea") == 0 ||
           str_icmp_cstr(elem->tag_name(), "button") == 0;
}

static DomElement* radiant_first_invalid_form_control(DomNode* node,
                                                       DocState* state) {
    for (DomNode* current = node; current; current = current->next_sibling) {
        if (!current->is_element()) continue;
        DomElement* elem = current->as_element();
        if (radiant_is_constraint_control(elem) &&
                state_get_bool(state, elem, STATE_INVALID)) {
            return elem;
        }
        DomElement* nested = radiant_first_invalid_form_control(
            elem->first_child, state);
        if (nested) return nested;
    }
    return nullptr;
}

RADIANT_C_API Item fn_radiant_check_validity(Item form_item) {
    DomElement* form = radiant_dom_element_from_item(form_item, "CHECK_VALIDITY");
    if (!form || !form->tag_name() || str_icmp_cstr(form->tag_name(), "form") != 0) {
        return radiant_bool_item(false);
    }
    DomDocument* doc = radiant_dom_document_from_node((DomNode*)form);
    DocState* state = doc ? radiant_document_ensure_state(doc, "CHECK_VALIDITY")
                            : nullptr;
    if (!state) return radiant_bool_item(false);

    // A live author-script realm owns invalid-event dispatch. Reuse its
    // established validity bridge so every invalid control receives the event.
    if (doc->js_has_dom_realm) {
        Item valid = dom_check_validity_bridge(form_item);
        if (!is_truthy(valid)) {
            dom_focus_first_invalid_form_control((void*)form);
        }
        return radiant_bool_item(is_truthy(valid));
    }

    // F3 owns the constraint pass and publishes one canonical :invalid bit.
    // Submission consumes that verdict directly; rebuilding a JS ValidityState
    // here crosses into a realm that script-less Lambda evaluators do not own.
    DomElement* invalid = radiant_first_invalid_form_control(
        form->first_child, state);
    if (invalid) focus_set_programmatic(state, (View*)invalid);
    return radiant_bool_item(invalid == nullptr);
}

RADIANT_C_API Item fn_radiant_reset_form(Item form_item) {
    DomElement* form = radiant_dom_element_from_item(form_item, "RESET_FORM");
    if (!form || !form->tag_name() || str_icmp_cstr(form->tag_name(), "form") != 0) {
        return radiant_bool_item(false);
    }
    dom_form_reset_bridge(form_item);
    return radiant_bool_item(true);
}

static uint64_t g_radiant_form_boundary_serial = 1;

RADIANT_C_API Item fn_radiant_form_boundary() {
    char boundary[64];
    snprintf(boundary, sizeof(boundary), "----LambdaFormBoundary-%llu",
             (unsigned long long)g_radiant_form_boundary_serial++);
    return radiant_string_item(boundary);
}

RADIANT_C_API Item fn_radiant_navigation_destination(Item source_item,
                                                      Item url_item,
                                                      Item target_root_item) {
    DomElement* source = radiant_dom_element_from_item(source_item,
                                                        "NAVIGATION_DESTINATION");
    DomElement* target_root = radiant_dom_element_from_item(target_root_item,
                                                             "NAVIGATION_DESTINATION");
    const char* raw_url = fn_to_cstr(url_item);
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_obj_new());
    radiant_rooted_obj_set(result, "kind", radiant_string_item("document"));
    radiant_rooted_obj_set(result, "fragment", ItemNull);
    if (!source || !source->doc || !target_root || !target_root->doc ||
        !raw_url || !raw_url[0]) {
        return result.get();
    }
    Url* resolved = source->doc->url
        ? url_parse_with_base(raw_url, source->doc->url) : url_parse(raw_url);
    if (!resolved || !url_is_valid(resolved)) {
        if (resolved) url_destroy(resolved);
        return result.get();
    }
    const char* hash = url_get_hash(resolved);
    if (hash && hash[0] == '#' && target_root->doc->url &&
        radiant_urls_match_without_fragment(target_root->doc->url, resolved)) {
        radiant_rooted_obj_set(result, "kind", radiant_string_item("fragment"));
        radiant_rooted_obj_set(result, "fragment", radiant_string_item(hash + 1));
    }
    url_destroy(resolved);
    return result.get();
}

RADIANT_C_API Item fn_radiant_request_navigation(Item request_item) {
    Item source_item = radiant_obj_get(request_item, "source");
    if (!radiant_item_is_missing(source_item)) {
        DomElement* source = radiant_dom_element_from_item(source_item,
                                                            "REQUEST_NAVIGATION");
        Item target_item = radiant_obj_get(request_item, "target");
        DomElement* target = radiant_item_is_missing(target_item) ? nullptr :
            radiant_dom_element_from_item(target_item, "REQUEST_NAVIGATION");
        DomElement* fragment = nullptr;
        Item fragment_item = radiant_obj_get(request_item, "fragment_target");
        if (!radiant_item_is_missing(fragment_item)) {
            fragment = radiant_dom_element_from_item(fragment_item,
                                                      "REQUEST_NAVIGATION");
        }
        const char* url = fn_to_cstr(radiant_obj_get(request_item, "url"));
        const char* kind = fn_to_cstr(radiant_obj_get(request_item, "target_kind"));
        const char* target_name = fn_to_cstr(radiant_obj_get(request_item,
                                                              "target_name"));
        RadiantNavigationTargetKind target_kind = kind && strcmp(kind, "new") == 0
            ? RADIANT_NAVIGATION_TARGET_NEW : RADIANT_NAVIGATION_TARGET_EXISTING;
        return radiant_bool_item(radiant_queue_navigation_request(
            source, url, target, target_kind, target_name, fragment));
    }

    const char* target = fn_to_cstr(radiant_obj_get(request_item, "target"));
    const char* url = fn_to_cstr(radiant_obj_get(request_item, "url"));
    const char* method = fn_to_cstr(radiant_obj_get(request_item, "method"));
    const char* enctype = fn_to_cstr(radiant_obj_get(request_item, "enctype"));
    const char* body = fn_to_cstr(radiant_obj_get(request_item, "body"));
    if (!target || !target[0]) target = "_self";
    if (!method || !method[0]) method = "get";
    if (!enctype || !enctype[0]) enctype = "application/x-www-form-urlencoded";
    if (!url || !url[0]) return radiant_bool_item(false);

    // The browsing layer owns network transport; this waist records the
    // serialized request while handing its URL/target to document navigation.
    log_info("FORM_NAVIGATION_HANDOFF method=%s enctype=%s target=%s url=%s body=%s",
             method, enctype, target, url, body ? body : "");
    return radiant_bool_item(dom_navigate_submit_target(target, url));
}

RADIANT_C_API Item fn_radiant_radio_group(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "RADIO_GROUP");
    if (!elem) return ItemNull;
    const char* name = elem->get_attribute("name");
    // an unnamed radio forms no group; it is its own sole member
    if (!name || !name[0]) return radiant_array_new_item(0);
    // skip = nullptr: the group includes the subject, which is what form.ls
    // relies on when it clears every member before checking the clicked one.
    return radiant_named_peer_array(radiant_radio_scope(elem), name,
                                    radiant_named_peer_is_radio, nullptr);
}

// HTML 4.11.1 exclusive accordion: <details> sharing a non-empty `name` in one
// node tree form a group of which at most one member may be open. Two
// deliberate differences from radio_group:
//   * the scope is the node tree, never the form owner — details grouping has
//     nothing to do with form ownership;
//   * the subject is excluded, so the policy can close "the others" without
//     needing node identity to recognise itself in its own group.
RADIANT_C_API Item fn_radiant_details_group(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "DETAILS_GROUP");
    if (!elem) return ItemNull;
    const char* name = elem->get_attribute("name");
    // an absent or empty name forms no group, so the subject stands alone
    if (!name || !name[0]) return radiant_array_new_item(0);
    DomDocument* doc = radiant_dom_document_from_node((DomNode*)elem);
    return radiant_named_peer_array(doc ? (DomNode*)doc->root : nullptr, name,
                                    radiant_named_peer_is_details, elem);
}

extern "C" bool radiant_select_dropdown_is_open(void* dom_node);
extern "C" bool radiant_select_set_dropdown_open(void* dom_node, bool open);

RADIANT_C_API Item fn_radiant_dropdown_open(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "DROPDOWN_OPEN");
    if (!elem) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(radiant_select_dropdown_is_open((void*)elem) ? 1 : 0)};
}

RADIANT_C_API Item fn_radiant_set_dropdown_open(Item node_item, Item open_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "SET_DROPDOWN_OPEN");
    if (!elem) return (Item){.item = b2it(0)};
    bool ok = radiant_select_set_dropdown_open((void*)elem, is_truthy(open_item));
    return (Item){.item = b2it(ok ? 1 : 0)};
}

// The package chooses activation by declaring this behavior; native resolves
// `popovertarget` and applies the live visibility transition once.
RADIANT_C_API Item fn_radiant_activate_popover(Item node_item) {
    DomElement* button = radiant_dom_element_from_item(node_item, "ACTIVATE_POPOVER");
    if (!button) return radiant_bool_item(false);
    void* popover = dom_popover_target_for_button((void*)button);
    if (!popover) return radiant_bool_item(false);
    int action = dom_popover_target_action((void*)button);
    return radiant_bool_item(dom_activate_popover(popover, action, button));
}

RADIANT_C_API Item fn_radiant_keyboard_click(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "KEYBOARD_CLICK");
    return radiant_bool_item(elem && radiant_keyboard_click_from_package((void*)elem));
}

RADIANT_C_API Item fn_radiant_forward_label_click(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "FORWARD_LABEL_CLICK");
    return radiant_bool_item(elem && radiant_forward_label_click_from_package((void*)elem));
}

RADIANT_C_API Item fn_radiant_keyboard_command(Item node_item, Item name_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "KEYBOARD_COMMAND");
    const char* name = fn_to_cstr(name_item);
    return radiant_bool_item(elem && name && name[0] &&
        radiant_keyboard_command_from_package((void*)elem, name));
}

// Option count for a <select>; the option list itself is layout-owned.
RADIANT_C_API Item fn_radiant_option_count(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "OPTION_COUNT");
    if (!elem || !elem->form_control()) return ItemNull;
    return radiant_int_item((int64_t)elem->form_control()->option_count);
}

RADIANT_C_API Item fn_radiant_selected_index(Item node_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "SELECTED_INDEX", &elem);
    if (!state) return ItemNull;
    return radiant_int_item((int64_t)form_control_get_selected_index(state, (View*)elem));
}

// Selecting by index goes through the DOM setter, not straight to view state
// (F21). The two were separate writers: this one moved the painted index while
// `option.selected`, `select.value` and the submitted entry kept the old
// selection, so a committed dropdown choice was invisible to script and to the
// server. `_select_set_selected_index` sets every option's selectedness and
// syncs the view state itself.
RADIANT_C_API Item fn_radiant_set_selected_index(Item node_item, Item index_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "SET_SELECTED_INDEX", &elem);
    if (!state || !elem) return (Item){.item = b2it(0)};
    dom_select_set_selected_index(elem, index_item);
    doc_state_request_repaint(state);
    return (Item){.item = b2it(1)};
}

// Custom-validity read, for the dom package's constraint validation (F3). The
// control's value is not here: it is engine-backed state, read through
// get_state(elem, "value") like every other state name (ES4).
RADIANT_C_API Item fn_radiant_custom_validity(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "CUSTOM_VALIDITY");
    if (!elem || !elem->form_control()) return radiant_string_item("");
    const char* msg = elem->form_control()->custom_validity_msg;
    return radiant_string_item(msg ? msg : "");
}

// Is this control one that holds editable text? The dom package's catch-all
// `view <input>` template matches every input, including checkbox and radio,
// so the validation handlers gate on this the same way the retired native pass
// gated on tc_is_text_control — a checkbox's value attribute is not a value to
// length-check or parse.
RADIANT_C_API Item fn_radiant_text_control(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "TEXT_CONTROL");
    if (!elem) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(tc_is_text_control(elem) ? 1 : 0)};
}

// ---- F5: the editing waist -------------------------------------------------
//
// Three unit systems meet here and the conversions live only in this block:
// the buffer is UTF-8 *bytes*, the selection IDL is *UTF-16* code units (that
// is what selectionStart means), and everything Lambda sees is *codepoints* —
// `len`, `slice` and `ord` are all codepoint-indexed, so a template computing
// `slice(value, 0, start)` can only be handed codepoint offsets (ES9).

// Resolve the control's live buffer for offset conversion.
static const char* radiant_tc_buffer(DomElement* elem, uint32_t* out_len) {
    *out_len = 0;
    FormControlProp* f = elem ? elem->form_control() : nullptr;
    if (!f) return nullptr;
    if (f->current_value) { *out_len = f->current_value_len; return f->current_value; }
    if (f->value) { *out_len = (uint32_t)strlen(f->value); return f->value; }
    return "";
}

static uint32_t radiant_cp_to_u16(const char* buf, uint32_t len, uint32_t cp) {
    size_t byte_off = str_utf8_char_to_byte(buf, len, cp);
    if (byte_off == STR_NPOS || byte_off > len) byte_off = len;
    return tc_utf8_to_utf16_length(buf, (uint32_t)byte_off);
}

static uint32_t radiant_u16_to_cp(const char* buf, uint32_t len, uint32_t u16) {
    uint32_t byte_off = tc_utf16_to_utf8_offset(buf, len, u16);
    return (uint32_t)str_utf8_byte_to_char(buf, len, byte_off);
}

// Caret/selection reads, in codepoints.
static Item radiant_selection_edge(Item node_item, const char* op, bool want_end) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, op, &elem);
    if (!state || !elem) return ItemNull;
    uint32_t s = 0, e = 0; uint8_t dir = 0;
    form_control_get_selection(state, (View*)elem, &s, &e, &dir);
    uint32_t len = 0;
    const char* buf = radiant_tc_buffer(elem, &len);
    if (!buf) return ItemNull;
    return radiant_int_item((int64_t)radiant_u16_to_cp(buf, len, want_end ? e : s));
}

RADIANT_C_API Item fn_radiant_selection_start(Item node_item) {
    return radiant_selection_edge(node_item, "SELECTION_START", false);
}

RADIANT_C_API Item fn_radiant_selection_end(Item node_item) {
    return radiant_selection_edge(node_item, "SELECTION_END", true);
}

RADIANT_C_API Item fn_radiant_set_selection(Item node_item, Item start_item, Item end_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "SET_SELECTION", &elem);
    if (!state || !elem) return (Item){.item = b2it(0)};
    uint32_t len = 0;
    const char* buf = radiant_tc_buffer(elem, &len);
    if (!buf) return (Item){.item = b2it(0)};
    int64_t s = it2l(start_item), e = it2l(end_item);
    if (s < 0) s = 0;
    if (e < s) e = s;
    form_control_set_selection(state, (View*)elem,
                               radiant_cp_to_u16(buf, len, (uint32_t)s),
                               radiant_cp_to_u16(buf, len, (uint32_t)e), 0);
    return (Item){.item = b2it(1)};
}

// Counts splices this waist has performed. The engine samples it either side of
// a beforeinput dispatch so it can tell "the applier edited" from "the applier
// claimed the intent but changed nothing" — a maxlength-blocked keystroke is
// the second, and it must not produce an `input` event.
static uint64_t g_radiant_splice_epoch = 0;

extern "C" uint64_t radiant_splice_epoch(void) { return g_radiant_splice_epoch; }

// The splice itself stays native (ES9): the template decides *what* range is
// replaced with *what* text, the engine owns the buffer, the mirrors and the
// caret. Events are deliberately not fired here — this runs inside beforeinput,
// and the engine dispatches `input` after the applier returns, exactly as it
// does for its own splice.
// F9: the caret-operation waist. The template names a WHATWG operation; native
// resolves where it lands and performs it after the dispatch returns. Reported
// through an epoch for the same reason `request_change` is — a primitive has no
// EventContext, and moving the caret dispatches events that need one.
extern "C" void radiant_caret_operation_request(const char* operation, bool extend);

extern "C" int editing_controller_caret_surface_kind(DocState* state);

// Which surface the caret sits in. Resolving it is mechanism; what a key means
// there is policy, and the two surfaces genuinely differ — a single-line input
// has no vertical motion, a rich surface has no value boundary.
// F11: the dropdown's hover cursor — which option is highlighted while the
// popup is open. Storage and paint stay native; which key moves it does not.
static uint32_t radiant_u16_to_cp(const char* text, uint32_t u16) {
    if (!text) return 0;
    uint32_t bytes = (uint32_t)strlen(text);
    uint32_t byte_off = tc_utf16_to_utf8_offset(text, bytes, u16);
    return (uint32_t)str_utf8_byte_to_char(text, bytes, byte_off);
}

static uint32_t radiant_cp_to_u16(const char* text, uint32_t cp) {
    if (!text) return 0;
    uint32_t bytes = (uint32_t)strlen(text);
    size_t byte_off = str_utf8_char_to_byte(text, bytes, cp);
    if (byte_off == STR_NPOS || byte_off > bytes) byte_off = bytes;
    return tc_utf8_to_utf16_length(text, (uint32_t)byte_off);
}

static DomEditInvocation* radiant_dom_edit_invocation(Item node_item,
                                                      Item token_item,
                                                      const char* operation,
                                                      DomElement** out_elem) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, operation, &elem);
    int64_t token = it2l(token_item);
    if (out_elem) *out_elem = elem;
    if (!state || !elem || token <= 0) return nullptr;
    return dom_edit_invocation_lookup(state, elem, (uint64_t)token);
}

// The DOM behavior package keeps its own immutable editing session. This
// bridge provides only a document-owned, precisely rooted value slot; native
// code neither constructs nor reads the session's policy fields (D10.2.1).
RADIANT_C_API Item fn_radiant_dom_edit_session(Item node_item) {
    DocState* state = radiant_state_for_element(node_item, "DOM_EDIT_SESSION",
                                                nullptr);
    if (!state || !state->editing.dom_edit_session_rooted) return ItemNull;
    return (Item){.item = state->editing.dom_edit_session_root};
}

RADIANT_C_API Item fn_radiant_dom_set_edit_session(Item node_item,
                                                    Item session_item) {
    DocState* state = radiant_state_for_element(node_item,
                                                "DOM_SET_EDIT_SESSION",
                                                nullptr);
    if (!state) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> session_root(roots, session_item);
    if (!roots.valid()) return ItemNull;
    // Session updates made while a package DOM transaction is open must roll
    // back with its ordinary DOM writes; the waist retains only this opaque
    // root, never any package-owned policy fields (D10.2.1, D6.3.3).
    if (!dom_edit_transaction_snapshot_edit_session(state)) return ItemNull;
    if (!state->editing.dom_edit_session_rooted) {
        state->editing.dom_edit_session_root = ItemNull.item;
        if (!heap_try_register_gc_root(&state->editing.dom_edit_session_root)) {
            return ItemNull;
        }
        state->editing.dom_edit_session_rooted = true;
    }
    state->editing.dom_edit_session_root = session_root.get().item;
    return session_root.get();
}

RADIANT_C_API Item fn_radiant_bind_model_edit_surface(Item node_item,
                                                       Item revision_item) {
    DomElement* element = radiant_dom_element_from_item(
        node_item, "BIND_MODEL_EDIT_SURFACE");
    int64_t revision = it2l(revision_item);
    if (!element || revision < 0) return ItemNull;
    uint64_t handle = radiant_model_edit_surface_bind(
        element, (uint64_t)revision);
    return handle == 0 ? ItemNull : radiant_int_item((int64_t)handle);
}

RADIANT_C_API Item fn_radiant_finish_model_edit(Item surface_item,
                                                Item result_item) {
    RootFrame roots(1);
    Rooted<Item> result_root(roots, result_item);
    if (!roots.valid()) return radiant_bool_item(false);
    return radiant_bool_item(radiant_finish_model_edit(
        surface_item, result_root.get()));
}

RADIANT_C_API Item fn_radiant_source_drag_position(Item node, Item x, Item y) {
    DomElement* host = radiant_dom_element_from_item(node, "SOURCE_DRAG_POSITION");
    float px, py;
    if (!host || !radiant_item_to_float(x, &px) || !radiant_item_to_float(y, &py)) return ItemNull;
    return radiant_source_drag_position(host, px, py);
}

// Application-window rows: the node names its document, and the window host
// refuses any document other than the one it presents.
static DomDocument* radiant_window_document_from_item(Item node_item, const char* op) {
    DomNode* node = radiant_dom_node_from_item(node_item, op);
    return node ? radiant_dom_document_from_node(node) : nullptr;
}

static uint64_t radiant_audio_open_pcm(DomDocument* doc, const MapReader& fields) {
    const auto left = fields.get("left").asArray();
    const auto right = fields.get("right").asArray();
    const auto rate = fields.get("rate").asInt();
    const auto skip = fields.get("skip").asInt();
    const auto lead = fields.get("lead").asInt();
    const auto peak = fields.get("peak").asInt();
    const auto gains = fields.get("gains").asArray();
    const auto number = [](ItemReader value) { return value.isInt() ? (double)value.asInt() : value.asFloat(); };
    const double gain_left = number(gains.get(0)), gain_right = number(gains.get(1));
    // Stage only bounded, finite samples before admitting the voice to the document.
    constexpr int64_t max_frames = 1 << 20;
    if (!left.isValid() || !right.isValid() || left.length() != right.length() || rate < 8000 || rate > 192000 ||
        skip < 0 || skip > left.length() || lead < 0 || lead > max_frames ||
        peak < 1 || peak > INT16_MAX || !isfinite(gain_left) || !isfinite(gain_right) ||
        gains.length() != 2) return 0;
    const auto used = left.length() - skip;
    if (used > max_frames - lead || used + lead == 0) return 0;
    const size_t budget = radiant_audio_available_pcm(doc);
    if (!budget) return 0;
    auto* pcm = (int16_t*)mem_calloc((size_t)(used + lead) * 2, sizeof(int16_t), MEM_CAT_RENDER);
    if (!pcm) return 0;
    bool valid = true;
    for (int64_t i = 0; i < used; i++) {
        auto a = left.get(i + skip), b = right.get(i + skip);
        const double l = number(a) * gain_left, r = number(b) * gain_right;
        if (!isfinite(l) || !isfinite(r)) {
            valid = false;
            break;
        }
        pcm[(i + lead) * 2] = (int16_t)(fmax(-1.0, fmin(1.0, l)) * peak);
        pcm[(i + lead) * 2 + 1] = (int16_t)(fmax(-1.0, fmin(1.0, r)) * peak);
    }
    auto* player = valid ? rdt_audio_open_pcm16(pcm, (size_t)(used + lead), (unsigned)rate, budget) : nullptr;
    mem_free(pcm);
    return radiant_audio_adopt(doc, player);
}

RADIANT_C_API Item fn_radiant_audio_open(Item node_item, Item bytes) {
    DomDocument* doc = radiant_window_document_from_item(node_item, "AUDIO_OPEN");
    if (!doc) return ItemNull;
    const uint64_t token = get_type_id(bytes) == LMD_TYPE_BINARY
        ? radiant_audio_open(doc, binary_data(bytes.get_binary()), bytes.get_binary()->len)
        : radiant_audio_open_pcm(doc, ItemReader(bytes.to_const()).asMap());
    return token ? radiant_int_item((int64_t)token) : ItemNull;
}

// D11.3.2: the procedural seam consumes copied requests; grants remain exclusively host-owned.
RADIANT_C_API Item fn_radiant_audio_capture(Item node_item, Item request_item) {
    DomDocument* doc = radiant_window_document_from_item(node_item, "AUDIO_CAPTURE");
    ItemReader request(request_item.to_const()); if (!doc || !request.isMap()) return ItemNull;
    MapReader fields = request.asMap(); ItemReader op = fields.get("op"), id = fields.get("token");
    const char* operation = op.isString() ? op.cstring() : op.isSymbol() ? op.asSymbol()->chars : nullptr;
    if (!operation) return ItemNull;
    // S4.9.1: tickets accept exact integer carriers; floating identities must stay in the JS safe range.
    int64_t number = 0;
    uint64_t token = lambda_item_to_int64_exact(id.item(), &number) && number > 0 &&
        (id.getType() != LMD_TYPE_FLOAT || number <= INT64_C(9007199254740991)) ? (uint64_t)number : 0;
    bool read = !strcmp(operation, "read"); unsigned frames = AUDIO_CAPTURE_PACKET;
    if (!strcmp(operation, "open")) token = radiant_capture_open(doc);
    else if (!token) return ItemNull;
    else if (!strcmp(operation, "stop")) { if (!radiant_capture_stop(doc, token)) return ItemNull; }
    else if (!strcmp(operation, "monitor")) {
        ItemReader gain = fields.get("gain"); float volume = 0;
        if (!gain.isNumber() || !radiant_item_to_float(gain.item(), &volume) || !radiant_capture_monitor(doc, token, volume)) return ItemNull;
    } else if (read) {
        ItemReader count = fields.get("frames");
        if (!count.isNull()) {
            if (!lambda_item_to_int64_exact(count.item(), &number) || number < 1 || number > AUDIO_CAPTURE_PACKET) return ItemNull;
            frames = (unsigned)number;
        }
    } else if (strcmp(operation, "status")) return ItemNull;
    AudioCaptureInfo info = {}; if (!radiant_capture_info(doc, token, &info)) return ItemNull;
    float pcm[AUDIO_CAPTURE_PACKET * 2]; unsigned count = 0; uint64_t first = info.pcm.next_frame;
    if (read) {
        count = radiant_capture_read(doc, token, pcm, frames, &first);
        if (!radiant_capture_info(doc, token, &info)) return ItemNull;
    }
    RootedValueBuilder result;
    result.put("token", box_uint64_value(token)); result.put("state", radiant_string_item(info.state));
    result.put("granted", radiant_bool_item(info.granted)); result.put("rate", radiant_int_item(AUDIO_BUS_RATE));
    result.put("channels", radiant_int_item(2)); result.put("format", radiant_string_item("f32le"));
    result.put("start_ms", radiant_float_item(info.start_ms)); result.put("next_frame", box_uint64_value(info.pcm.next_frame));
    result.put("captured", box_uint64_value(info.pcm.captured)); result.put("dropped", box_uint64_value(info.pcm.dropped));
    result.put("read_frames", box_uint64_value(info.pcm.read_frames)); result.put("queued", radiant_int_item(info.pcm.queued));
    result.put("capacity", radiant_int_item(info.pcm.capacity)); result.put("peak", radiant_float_item(info.pcm.peak));
    result.put("rms", radiant_float_item(info.pcm.rms)); result.put("monitor_gain", radiant_float_item(info.monitor_gain));
    result.put("monitor_lost", radiant_bool_item(info.monitor_lost)); result.put("monitor_dropped", box_uint64_value(info.pcm.monitor_dropped));
    if (read) {
        unsigned char bytes[AUDIO_CAPTURE_PACKET * 8];
        for (unsigned i = 0; i < count * 2; i++) { uint32_t bits; memcpy(&bits, pcm + i, 4); write_le32(bytes + i * 4, bits); }
        result.put("first_frame", box_uint64_value(first)); result.put("frames", radiant_int_item(count));
        result.put("data", Item{.item=x2it(heap_binary_from_bytes((const char*)bytes, count * 8))});
    }
    return result.value.get();
}

enum RadiantAudioOperation { AUDIO_PLAY, AUDIO_PAUSE, AUDIO_CLOSE, AUDIO_STATE };
static Item radiant_audio_operation(Item node_item, Item token_item,
    RadiantAudioOperation operation, Item volume_item = ItemNull) {
    DomDocument* doc = radiant_window_document_from_item(node_item, "AUDIO_CONTROL");
    TypeId type = get_type_id(token_item);
    int64_t token = type == LMD_TYPE_INT || type == LMD_TYPE_INT64 ? it2l(token_item) : 0;
    if (operation == AUDIO_STATE) return radiant_string_item(doc && token > 0
        ? radiant_audio_state(doc, (uint64_t)token) : nullptr);
    if (!doc || token <= 0) return radiant_bool_item(false);
    switch (operation) {
        case AUDIO_PLAY: {
            float volume = 0;
            return radiant_bool_item(radiant_item_to_float(volume_item, &volume) &&
                radiant_audio_play(doc, (uint64_t)token, volume));
        }
        case AUDIO_PAUSE: return radiant_bool_item(radiant_audio_pause(doc, (uint64_t)token));
        case AUDIO_CLOSE: return radiant_bool_item(radiant_audio_close(doc, (uint64_t)token));
        default: return radiant_bool_item(false);
    }
}
RADIANT_C_API Item fn_radiant_audio_play(Item node, Item token, Item volume) { return radiant_audio_operation(node, token, AUDIO_PLAY, volume); }
RADIANT_C_API Item fn_radiant_audio_pause(Item node, Item token) { return radiant_audio_operation(node, token, AUDIO_PAUSE); }
RADIANT_C_API Item fn_radiant_audio_close(Item node, Item token) { return radiant_audio_operation(node, token, AUDIO_CLOSE); }
RADIANT_C_API Item fn_radiant_audio_state(Item node, Item token) { return radiant_audio_operation(node, token, AUDIO_STATE); }

RADIANT_C_API Item fn_radiant_midi_open(Item node, Item performance, Item font) {
    DomElement* owner = radiant_dom_element_from_item(node, "MIDI_OPEN");
    ItemReader data(performance.to_const());
    if (!owner || !data.isMap() || get_type_id(font) != LMD_TYPE_BINARY) return ItemNull;
    MapReader model = data.asMap();
    ItemReader rows = model.get("events"), duration = model.get("seconds");
    if (!rows.isArray() || !duration.isNumber()) return ItemNull;
    ArrayReader array = rows.asArray();
    int64_t count = array.length();
    if (count < 1 || count > 200000) return ItemNull;
    auto* events = (MidiEvent*)mem_alloc((size_t)count * sizeof(MidiEvent), MEM_CAT_RENDER);
    if (!events) return ItemNull;
    bool valid = true;
    for (int64_t i = 0; i < count && valid; i++) {
        ItemReader entry = array.get(i);
        if (!entry.isMap()) { valid = false; break; }
        MapReader e = entry.asMap();
        ItemReader time = e.get("seconds"), status = e.get("status"), a = e.get("a"), b = e.get("b");
        double values[] = {it2d(status.item()), it2d(a.item()), it2d(b.item())};
        valid = time.isNumber() && status.isNumber() && a.isNumber() && b.isNumber();
        for (double value : values) valid = valid && isfinite(value) && value == floor(value) && value >= 0 && value <= 255;
        if (valid) events[i] = {it2d(time.item()), (uint8_t)values[0], (uint8_t)values[1], (uint8_t)values[2]};
    }
    uint64_t token = valid ? radiant_midi_open(owner, events, (size_t)count, it2d(duration.item()),
        binary_data(font.get_binary()), font.get_binary()->len) : 0;
    mem_free(events);
    return token ? radiant_int_item((int64_t)token) : ItemNull;
}
RADIANT_C_API Item fn_radiant_midi_command(Item node, Item token, Item command, Item value) {
    DomDocument* doc = radiant_window_document_from_item(node, "MIDI_COMMAND");
    ItemReader id(token.to_const()), number(value.to_const());
    if (!doc || !id.isInt() || id.asInt() <= 0 || get_type_id(command) != LMD_TYPE_STRING || !number.isNumber()) return radiant_bool_item(false);
    return radiant_bool_item(radiant_midi_command(doc, (uint64_t)id.asInt(), command.get_chars(), it2d(number.item())));
}
RADIANT_C_API Item fn_radiant_midi_info(Item node, Item token) {
    DomDocument* doc = radiant_window_document_from_item(node, "MIDI_INFO");
    ItemReader id(token.to_const()); MidiSnapshot snapshot;
    if (!doc || !id.isInt() || id.asInt() <= 0 || !radiant_midi_info(doc, (uint64_t)id.asInt(), &snapshot)) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_obj_new());
    radiant_rooted_obj_set(result, "state", radiant_string_item(midi_player_state_name(snapshot.state)));
    radiant_rooted_obj_set(result, "position", radiant_float_item(snapshot.position));
    radiant_rooted_obj_set(result, "duration", radiant_float_item(snapshot.duration));
    radiant_rooted_obj_set(result, "speed", radiant_float_item(snapshot.speed));
    radiant_rooted_obj_set(result, "volume", radiant_float_item(snapshot.volume));
    radiant_rooted_obj_set(result, "mute", radiant_int_item(snapshot.mute));
    radiant_rooted_obj_set(result, "solo", radiant_int_item(snapshot.solo));
    radiant_rooted_obj_set(result, "reverb", radiant_float_item(snapshot.reverb));
    return result.get();
}

// speech synthesis rows (Radiant_Design_Speech.md §4.1).
static const char* speech_quality_name(uint8_t quality) {
    return quality == RDT_SPEECH_QUALITY_PREMIUM ? "premium" : quality == RDT_SPEECH_QUALITY_ENHANCED ? "enhanced" : "default";
}
static const char* speech_gender_name(uint8_t gender) {
    return gender == RDT_SPEECH_GENDER_MALE ? "male" : gender == RDT_SPEECH_GENDER_FEMALE ? "female" : "unspecified";
}
// voices come best first, so a page takes the first that fits its language and gender.
RADIANT_C_API Item fn_radiant_speech_voices(void) {
    // the reading document hears voiceschanged from now on (§3.5).
    radiant_speech_watch_voices((DomDocument*)dom_get_document());
    size_t count = radiant_speech_voices(nullptr, 0);
    if (count > 4096) count = 4096;
    auto* voices = count ? (RdtSpeechVoice*)mem_calloc(count, sizeof(RdtSpeechVoice), MEM_CAT_RENDER) : nullptr;
    if (count && !voices) return radiant_array_new_item(0);
    // the list can shrink between the two reads; never report unfilled entries.
    size_t filled = radiant_speech_voices(voices, count);
    if (filled < count) count = filled;
    RootFrame roots(2);
    Rooted<Item> list(roots, radiant_array_new_item((int)count)); // INT_CAST_OK: bounded voice count.
    Rooted<Item> entry(roots, ItemNull);
    for (size_t i = 0; i < count; i++) {
        entry.set(radiant_obj_new());
        radiant_rooted_obj_set(entry, "id", radiant_string_item(voices[i].id));
        radiant_rooted_obj_set(entry, "name", radiant_string_item(voices[i].name));
        radiant_rooted_obj_set(entry, "lang", radiant_string_item(voices[i].lang));
        radiant_rooted_obj_set(entry, "local", radiant_bool_item(voices[i].local));
        radiant_rooted_obj_set(entry, "quality", radiant_string_item(speech_quality_name(voices[i].quality)));
        radiant_rooted_obj_set(entry, "gender", radiant_string_item(speech_gender_name(voices[i].gender)));
        radiant_array_push_item(list.get(), entry.get());
    }
    mem_free(voices);
    return list.get();
}
// reads an optional speak option: a non-empty string, or a number within [lo, hi].
static bool speech_option_text(const MapReader& options, const char* key, const char** out) {
    ItemReader value = options.get(key);
    if (value.isNull()) return true;
    *out = value.isString() ? value.cstring() : value.isSymbol() ? value.asSymbol()->chars : nullptr;
    return *out && **out;
}
static bool speech_option_number(const MapReader& options, const char* key, float lo, float hi, float* out) {
    ItemReader value = options.get(key);
    if (value.isNull()) return true;
    float number = 0;
    if (!radiant_item_to_float(value.item(), &number) || !(number >= lo && number <= hi)) return false;
    *out = number;
    return true;
}
RADIANT_C_API Item fn_radiant_speak(Item node, Item utterance, Item options_item) {
    DomElement* owner = radiant_dom_element_from_item(node, "SPEAK");
    if (!owner) return ItemNull;
    SpeechOptions options = {nullptr, nullptr, 1.0f, 1.0f, 1.0f, -1};
    ItemReader opts(options_item.to_const());
    const char* problem = nullptr;
    float at = -1;
    if (!opts.isNull()) {
        if (!opts.isMap()) problem = "speak options must be a map";
        else {
            MapReader map = opts.asMap();
            if (!speech_option_text(map, "voice", &options.voice_id)) problem = "speak option voice must be a voice id";
            else if (!speech_option_text(map, "lang", &options.lang)) problem = "speak option lang must be a language tag";
            else if (!speech_option_number(map, "rate", 0.1, 10, &options.rate)) problem = "speak option rate must be 0.1 to 10";
            else if (!speech_option_number(map, "pitch", 0, 2, &options.pitch)) problem = "speak option pitch must be 0 to 2";
            else if (!speech_option_number(map, "volume", 0, 1, &options.volume)) problem = "speak option volume must be 0 to 1";
            else if (!map.get("at").isNull() && !(radiant_item_to_float(map.get("at").item(), &at) && at >= 0 && at <= 86400))
                problem = "speak option at must be seconds on the audio clock (dom.audio_clock)";
        }
    }
    // seconds on the document sub-mix clock (Radiant_Design_Speech §3.4).
    if (at >= 0) options.at = at;
    SpeechText text = {};
    const char* error = nullptr;
    uint64_t token = 0;
    if (!problem) {
        ItemReader value(utterance.to_const());
        bool built = value.isString() ? speech_text_from_string(value.asString()->chars, value.asString()->len, &text)
            : speech_text_from_markup(utterance, &text);
        // radiant_speech_speak owns the text from here, refused or not.
        if (!built) problem = text.error[0] ? text.error : "the utterance must be a string or a <speak> element";
        else if (!(token = radiant_speech_speak(owner, &text, &options, &error))) problem = error;
    }
    if (token) return radiant_int_item((int64_t)token);
    // refusals are visible (S7.4.2): a speecherror on the owner, and null here.
    radiant_speech_report_error(owner, problem);
    speech_text_release(&text);
    return ItemNull;
}
RADIANT_C_API Item fn_radiant_speech_command(Item node, Item token, Item command) {
    DomDocument* doc = radiant_window_document_from_item(node, "SPEECH_COMMAND");
    ItemReader id(token.to_const());
    if (!doc || !id.isInt() || id.asInt() <= 0 || get_type_id(command) != LMD_TYPE_STRING) return radiant_bool_item(false);
    return radiant_bool_item(radiant_speech_command(doc, (uint64_t)id.asInt(), command.get_chars()));
}
// the document sub-mix clock in seconds, which `at:` schedules against (§3.4).
RADIANT_C_API Item fn_radiant_audio_clock(Item node) {
    DomDocument* doc = radiant_window_document_from_item(node, "AUDIO_CLOCK");
    return radiant_float_item(doc ? radiant_audio_clock(doc) : 0.0);
}
RADIANT_C_API Item fn_radiant_speech_info(Item node, Item token) {
    DomDocument* doc = radiant_window_document_from_item(node, "SPEECH_INFO");
    ItemReader id(token.to_const());
    SpeechInfo info;
    if (!doc || !id.isInt() || id.asInt() <= 0 || !radiant_speech_info(doc, (uint64_t)id.asInt(), &info)) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_obj_new());
    radiant_rooted_obj_set(result, "state", radiant_string_item(radiant_speech_state_name(info.state)));
    radiant_rooted_obj_set(result, "position", radiant_float_item(info.position));
    radiant_rooted_obj_set(result, "char_index", radiant_int_item(info.char_index));
    return result.get();
}

RADIANT_C_API Item fn_radiant_media_info(Item node) {
    DomElement* elem = radiant_dom_element_from_item(node, "MEDIA_INFO");
    MediaViewState* media = radiant_media_prepare(elem);
    if (!media) return ItemNull;
    rdt_video_pump_events();
    RdtVideo* player = media->player;
    RdtVideoState state = player ? rdt_video_get_state(player) :
        media->source_pending ? RDT_VIDEO_STATE_LOADING : RDT_VIDEO_STATE_IDLE;
    if (media->play_requested && !player && !media->source_pending && media->sources && media->sources->length)
        state = RDT_VIDEO_STATE_ERROR;
    if (state == RDT_VIDEO_STATE_PAUSED || state == RDT_VIDEO_STATE_ENDED || state == RDT_VIDEO_STATE_ERROR)
        media->play_requested = false;
    if (state == RDT_VIDEO_STATE_PLAYING) media->play_requested = media->native_play_requested = true;
    if (state == RDT_VIDEO_STATE_ERROR) media->play_error = 2;
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_obj_new());
    radiant_rooted_obj_set(result, "state", radiant_string_item(rdt_video_state_name(state)));
    radiant_rooted_obj_set(result, "audio_token", player && rdt_video_has_audio(player) ? box_uint64_value(media->audio_token) : ItemNull);
    radiant_rooted_obj_set(result, "generation", radiant_int_item((int64_t)media->source_generation));
    radiant_rooted_obj_set(result, "play_error", radiant_int_item(media->play_error));
    radiant_rooted_obj_set(result, "paused", radiant_bool_item(!media->play_requested));
    radiant_rooted_obj_set(result, "muted", radiant_bool_item(media->muted));
    radiant_rooted_obj_set(result, "has_source", radiant_bool_item(media->sources && media->sources->length));
    radiant_rooted_obj_set(result, "supported_source", radiant_bool_item(player || media->source_pending));
    radiant_rooted_obj_set(result, "ready_state", radiant_int_item(state >= RDT_VIDEO_STATE_READY && state < RDT_VIDEO_STATE_ERROR ? 4 : 0));
    radiant_rooted_obj_set(result, "current_time", radiant_float_item(player && media->opened ? rdt_video_get_current_time(player) : media->seek_time));
    radiant_rooted_obj_set(result, "duration", radiant_float_item(player && state >= RDT_VIDEO_STATE_READY && state < RDT_VIDEO_STATE_ERROR ? rdt_video_get_duration(player) : NAN));
    radiant_rooted_obj_set(result, "volume", radiant_float_item(media->volume));
    radiant_rooted_obj_set(result, "has_audio", radiant_bool_item(player && rdt_video_has_audio(player)));
    radiant_rooted_obj_set(result, "width", radiant_int_item(player ? rdt_video_get_width(player) : 0));
    radiant_rooted_obj_set(result, "height", radiant_int_item(player ? rdt_video_get_height(player) : 0));
    radiant_rooted_obj_set(result, "ended", radiant_bool_item(state == RDT_VIDEO_STATE_ENDED));
    return result.get();
}

RADIANT_C_API Item fn_radiant_media_command(Item node, Item command, Item value) {
    DomElement* elem = radiant_dom_element_from_item(node, "MEDIA_COMMAND");
    MediaViewState* media = radiant_media_prepare(elem);
    const char* action = get_type_id(command) == LMD_TYPE_STRING ? fn_to_cstr(command) : nullptr;
    if (!media || !action) return radiant_bool_item(false);
    RdtVideo* player = media->player;
    double number = 0;
    bool numeric = item_try_to_double(value, &number);
    if (strcmp(action, "load") == 0) {
        media_view_state_reset(media);
        radiant_media_prepare(elem);
    } else if (strcmp(action, "play") == 0) {
        if (value.item != ITEM_NULL && (!numeric || !isfinite(number) || number < 0)) return radiant_bool_item(false);
        media->play_error = 0;
        // audible playback shares the document activation gate with other audio (D11.3.1).
        if (!media->muted && media->volume > 0.0f && !radiant_document_may_start_audio(elem->doc)) {
            media->play_error = 1;
            return radiant_bool_item(false);
        }
        if (numeric) media->seek_time = number;
        else if (player && rdt_video_get_state(player) == RDT_VIDEO_STATE_ENDED) {
            media->seek_time = 0.0;
            rdt_video_seek(player, 0.0);
        }
        media->play_requested = true;
        media->native_play_requested = false;
        media = radiant_media_prepare(elem);
        if (!media || (media->player && rdt_video_get_state(media->player) == RDT_VIDEO_STATE_ERROR) ||
                (!media->player && !media->source_pending && media->sources && media->sources->length)) {
            if (media) { media->play_error = 2; media->play_requested = false; }
            return radiant_bool_item(false);
        }
    } else if (strcmp(action, "pause") == 0 || strcmp(action, "stop") == 0) {
        media->play_requested = false;
        media->native_play_requested = false;
        if (player) rdt_video_pause(player);
        if (strcmp(action, "stop") == 0) {
            media->seek_time = 0.0;
            if (player) rdt_video_seek(player, 0.0);
        }
    } else if (strcmp(action, "seek") == 0 && numeric && isfinite(number) && number >= 0) {
        media->seek_time = number;
        if (player) rdt_video_seek(player, number);
    } else if (strcmp(action, "volume") == 0 && numeric && isfinite(number) && number >= 0 && number <= 1) {
        if (!radiant_media_set_gain(elem->doc, media, (float)number, media->muted)) return radiant_bool_item(false);
    } else if (strcmp(action, "muted") == 0 && get_type_id(value) == LMD_TYPE_BOOL) {
        if (!radiant_media_set_gain(elem->doc, media, media->volume, value.item == ITEM_TRUE)) return radiant_bool_item(false);
        media->muted_override = true;
    } else if (strcmp(action, "loop") == 0 && get_type_id(value) == LMD_TYPE_BOOL) {
        if (player) rdt_video_set_loop(player, value.item == ITEM_TRUE);
    } else return radiant_bool_item(false);
    return radiant_bool_item(true);
}

RADIANT_C_API Item fn_radiant_set_relative_mouse(Item node, Item enabled) {
    DomElement* owner = radiant_dom_element_from_item(node, "SET_RELATIVE_MOUSE");
    return radiant_bool_item(get_type_id(enabled) == LMD_TYPE_BOOL &&
        radiant_window_set_relative_mouse(owner, it2b(enabled)));
}
RADIANT_C_API Item fn_radiant_relative_mouse_active(Item node) {
    DomElement* owner = radiant_dom_element_from_item(node, "RELATIVE_MOUSE_ACTIVE");
    return radiant_bool_item(radiant_window_relative_mouse_active(owner));
}

RADIANT_C_API Item fn_radiant_set_close_guard(Item node_item, Item armed_item) {
    DomDocument* doc = radiant_window_document_from_item(node_item, "SET_CLOSE_GUARD");
    if (!doc || get_type_id(armed_item) != LMD_TYPE_BOOL) return radiant_bool_item(false);
    return radiant_bool_item(radiant_window_set_close_guard(doc, is_truthy(armed_item)));
}

RADIANT_C_API Item fn_radiant_request_window_close(Item node_item) {
    DomDocument* doc = radiant_window_document_from_item(node_item, "REQUEST_WINDOW_CLOSE");
    return radiant_bool_item(doc && radiant_window_approve_close(doc));
}

RADIANT_C_API Item fn_radiant_set_window_fullscreen(Item node, Item enabled) {
    DomNode* owner = radiant_dom_node_from_item(node, "SET_WINDOW_FULLSCREEN");
    return radiant_bool_item(owner && get_type_id(enabled) == LMD_TYPE_BOOL &&
        radiant_window_set_fullscreen(owner, it2b(enabled)));
}

RADIANT_C_API Item fn_radiant_window_fullscreen(Item node) {
    return radiant_bool_item(radiant_window_fullscreen(
        radiant_dom_node_from_item(node, "WINDOW_FULLSCREEN")));
}

RADIANT_C_API Item fn_radiant_window_fullscreen_enabled(Item node) {
    return radiant_bool_item(radiant_window_fullscreen_enabled(
        radiant_dom_node_from_item(node, "WINDOW_FULLSCREEN_ENABLED")));
}

RADIANT_C_API Item fn_radiant_query_local_fonts(Item options) {
    RootFrame roots(4);
    Rooted<Item> opts(roots, options), names(roots, radiant_obj_get(opts.get(), "postscriptNames"));
    Rooted<Item> result(roots, ItemNull), entry(roots, ItemNull);
    if (!radiant_item_is_missing(names.get()) && !ItemReader(names.get().to_const()).isArray()) {
        return err2it_or_error(err_create_heap(ERR_INVALID_OPERATION,
            "query_local_fonts: postscriptNames must be an array", nullptr));
    }
    ArrayList* faces = font_query_local_fonts(nullptr);
    if (!faces) return err2it_or_error(err_create_heap(ERR_INVALID_OPERATION,
        "query_local_fonts: native font enumeration failed", nullptr));
    result.set(radiant_array_new_item(faces->length));
    for (int i = 0; i < faces->length; i++) {
        FontLocalFace* face = (FontLocalFace*)faces->data[i];
        if (!radiant_item_is_missing(names.get())) {
            bool matched = false;
            auto wanted = ItemReader(names.get().to_const()).asArray();
            for (int64_t j = 0; j < wanted.length(); j++) {
                ItemReader name = wanted.get(j);
                if (name.isString() && name.asString()->len == strlen(face->postscript_name) &&
                    memcmp(name.asString()->chars, face->postscript_name, name.asString()->len) == 0) {
                    matched = true;
                    break;
                }
            }
            if (!matched) continue;
        }
        entry.set(radiant_obj_new());
        radiant_rooted_obj_set(entry, "postscriptName", radiant_string_item(face->postscript_name));
        radiant_rooted_obj_set(entry, "fullName", radiant_string_item(face->full_name));
        radiant_rooted_obj_set(entry, "family", radiant_string_item(face->family));
        radiant_rooted_obj_set(entry, "style", radiant_string_item(face->style));
        radiant_array_push_item(result.get(), entry.get());
    }
    font_local_fonts_free(faces);
    return result.get();
}

RADIANT_C_API Item fn_radiant_set_window_title(Item node_item, Item title_item) {
    DomDocument* doc = radiant_window_document_from_item(node_item, "SET_WINDOW_TITLE");
    const char* title = fn_to_cstr(title_item);
    return radiant_bool_item(doc && title && radiant_window_set_title(doc, title));
}

RADIANT_C_API Item fn_radiant_set_window_min_width(Item node_item, Item width_item) {
    DomDocument* doc = radiant_window_document_from_item(node_item, "SET_WINDOW_MIN_WIDTH");
    if (!doc || get_type_id(width_item) != LMD_TYPE_INT) return radiant_bool_item(false);
    int64_t width = it2i(width_item);
    if (width <= 0 || width > INT_MAX) return radiant_bool_item(false);
    return radiant_bool_item(radiant_window_set_min_width(doc, (int)width));
}

// The text node an editing dispatch resolved to, and its range. Three scalar
// accessors rather than one map, matching selection_start/selection_end: the
// module has no map-building idiom, and a template reads these once each.
// Null when the edit did not land inside a single text node. Structural
// commands use the raw pending endpoints through their dedicated primitives.
RADIANT_C_API Item fn_radiant_dom_edit_node(Item node_item, Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_NODE", nullptr);
    if (!invocation || !invocation->text) return ItemNull;
    return radiant_dom_wrap_node((void*)invocation->text);
}

// Document-scoped behavior templates are attached to an ancestor such as
// <body>. Recover the invocation's canonical host through the explicit token;
// this is capability transport, not a command-policy lookup (D10.2.1).
RADIANT_C_API Item fn_radiant_dom_edit_target(Item node_item, Item token_item) {
    DomElement* receiver = nullptr;
    DocState* state = radiant_state_for_element(node_item, "DOM_EDIT_TARGET",
                                                &receiver);
    int64_t token = it2l(token_item);
    DomEditInvocation* invocation =
        state && receiver && token > 0
            ? dom_edit_invocation_lookup_document(state, (uint64_t)token)
            : nullptr;
    if (!invocation || !invocation->host ||
        invocation->host->doc != receiver->doc) {
        return ItemNull;
    }
    return radiant_dom_wrap_node(invocation->host);
}

static Item radiant_dom_edit_offset(Item node_item, Item token_item,
                                    const char* op, bool want_end) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(node_item,
        token_item, op, nullptr);
    if (!invocation) return ItemNull;
    DomText* text = invocation->text;
    if (!text) return ItemNull;
    const char* data = text->text ? text->text : "";
    uint32_t u16 = want_end ? invocation->text_end : invocation->text_start;
    return radiant_int_item((int64_t)radiant_u16_to_cp(data, u16));
}

RADIANT_C_API Item fn_radiant_dom_edit_start(Item node_item, Item token_item) {
    return radiant_dom_edit_offset(node_item, token_item, "DOM_EDIT_START", false);
}

RADIANT_C_API Item fn_radiant_dom_edit_end(Item node_item, Item token_item) {
    return radiant_dom_edit_offset(node_item, token_item, "DOM_EDIT_END", true);
}

// Generic live Range endpoints let package planners classify affected roots
// without asking native code to recognize a block, list, or formatting tag.
static Item radiant_dom_edit_container(Item node_item, Item token_item,
                                       const char* operation, bool want_end) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, operation, nullptr);
    DomNode* node = invocation ? (want_end ? invocation->end.node
                                            : invocation->start.node)
                               : nullptr;
    return node ? radiant_dom_wrap_node(node) : ItemNull;
}

RADIANT_C_API Item fn_radiant_dom_edit_start_container(Item node_item,
                                                       Item token_item) {
    return radiant_dom_edit_container(node_item, token_item,
                                      "DOM_EDIT_START_CONTAINER", false);
}

RADIANT_C_API Item fn_radiant_dom_edit_end_container(Item node_item,
                                                     Item token_item) {
    return radiant_dom_edit_container(node_item, token_item,
                                      "DOM_EDIT_END_CONTAINER", true);
}

// The planner records the captured document epoch so its plan can be audited
// against the same explicit capability every generic mutator validates.
RADIANT_C_API Item fn_radiant_dom_edit_epoch(Item node_item, Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_EPOCH", nullptr);
    return invocation ? radiant_int_item((int64_t)invocation->mutation_epoch)
                      : ItemNull;
}

// The resolved node's current text, so a template can compute a delete range
// without a second round trip through the DOM.
RADIANT_C_API Item fn_radiant_dom_edit_text(Item node_item, Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_TEXT", nullptr);
    if (!invocation || !invocation->text) return ItemNull;
    DomText* text = invocation->text;
    return radiant_string_item(text->text ? text->text : "");
}

// Insert at the edit's boundary, creating a text node when there is
// none. A different operation from a range replacement — `dom_replace_range`
// addresses an existing node — so it is named separately rather than folded in.
// Returns the new caret offset in codepoints, or null.
RADIANT_C_API Item fn_radiant_dom_insert_at_boundary(Item node_item,
                                                     Item token_item, Item text_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_INSERT_AT_BOUNDARY", nullptr);
    if (!invocation) return ItemNull;
    const char* data = fn_to_cstr(text_item);
    uint32_t caret_u16 = 0;
    if (!dom_edit_insert_at_boundary_u16(invocation, data ? data : "", &caret_u16)) {
        return ItemNull;
    }
    DomNode* caret = invocation->caret_node;
    const char* after = (caret && caret->is_text())
        ? (static_cast<DomText*>(caret)->text ? static_cast<DomText*>(caret)->text : "")
        : "";
    return radiant_int_item((int64_t)radiant_u16_to_cp(after, caret_u16));
}

// Place the caret in the resolved text node without editing it. Two arguments,
// deliberately: this exists because dom_replace_range could not grow a fifth.
RADIANT_C_API Item fn_radiant_dom_set_caret(Item node_item, Item token_item,
                                            Item offset_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_SET_CARET", nullptr);
    if (!invocation) return (Item){.item = b2it(0)};
    DomText* text = invocation->text;
    if (!text) return (Item){.item = b2it(0)};
    const char* data = text->text ? text->text : "";
    int64_t cp = it2l(offset_item);
    if (cp < 0) cp = 0;
    bool ok = dom_edit_set_caret_u16(invocation,
                                     radiant_cp_to_u16(data, (uint32_t)cp));
    return (Item){.item = b2it(ok ? 1 : 0)};
}

// Open one generic transaction before a package plan composes ordinary DOM
// tree/attribute steps. It validates only the opaque invocation capability;
// no command or structural policy reaches the waist (D10.2.1).
RADIANT_C_API Item fn_radiant_dom_edit_begin_transaction(Item node_item,
                                                         Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_BEGIN_TRANSACTION", nullptr);
    return radiant_bool_item(dom_edit_invocation_begin_transaction(invocation));
}

RADIANT_C_API Item fn_radiant_dom_edit_abort_transaction(Item node_item,
                                                         Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_ABORT_TRANSACTION", nullptr);
    return radiant_bool_item(dom_edit_invocation_abort_transaction(invocation));
}

// Retained history is a generic DOM transaction snapshot. The bridge exposes
// opaque document-local ids only; package code retains command and grouping
// policy while the waist owns identity-preserving replay (D10.2.1, D6.3.3).
RADIANT_C_API Item fn_radiant_edit_sync_selection(Item node, Item token) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(node, token, "EDIT_SYNC_SELECTION", nullptr);
    return radiant_bool_item(dom_edit_sync_selection(invocation));
}

RADIANT_C_API Item fn_radiant_dom_edit_retain_delta(Item node_item,
                                                    Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_RETAIN_DELTA", nullptr);
    uint64_t delta_id = dom_edit_invocation_retain_delta(invocation);
    return delta_id == 0 ? ItemNull : radiant_int_item((int64_t)delta_id);
}

RADIANT_C_API Item fn_radiant_dom_edit_replay_delta(Item node_item,
                                                    Item token_item,
                                                    Item delta_item,
                                                    Item undo_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_REPLAY_DELTA", nullptr);
    int64_t delta_id = it2l(delta_item);
    if (delta_id <= 0) return radiant_bool_item(false);
    return radiant_bool_item(dom_edit_invocation_replay_delta(invocation,
        (uint64_t)delta_id, it2b(undo_item) != 0));
}

RADIANT_C_API Item fn_radiant_dom_edit_release_delta(Item node_item,
                                                     Item delta_item) {
    DomElement* element = nullptr;
    DocState* state = radiant_state_for_element(node_item,
        "DOM_EDIT_RELEASE_DELTA", &element);
    int64_t delta_id = it2l(delta_item);
    return radiant_bool_item(state && element && delta_id > 0 &&
        dom_edit_release_retained_delta(state, element, (uint64_t)delta_id));
}

// Splice the resolved text node. Returns the new caret offset in codepoints, or
// null when the splice did not happen.
RADIANT_C_API Item fn_radiant_dom_replace_range(Item node_item, Item token_item,
                                                Item start_item, Item end_item,
                                                Item text_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_REPLACE_RANGE", nullptr);
    if (!invocation) return ItemNull;
    DomText* text = invocation->text;
    if (!text) return ItemNull;
    const char* data = text->text ? text->text : "";
    int64_t cp_start = it2l(start_item), cp_end = it2l(end_item);
    if (cp_start < 0) cp_start = 0;
    if (cp_end < cp_start) cp_end = cp_start;
    const char* repl = fn_to_cstr(text_item);
    uint32_t caret_u16 = 0;
    const char* repl_text = repl ? repl : "";
    if (!dom_edit_invocation_replace_range_u16(invocation, text,
                                    radiant_cp_to_u16(data, (uint32_t)cp_start),
                                    radiant_cp_to_u16(data, (uint32_t)cp_end),
                                    repl_text, &caret_u16)) {
        return ItemNull;
    }
    const char* after = text->text ? text->text : "";
    return radiant_int_item((int64_t)radiant_u16_to_cp(after, caret_u16));
}

// The codepoint offsets a wrap/unwrap addresses are converted against the
// resolved node's *current* text, so this helper has to run before the splits.
static bool radiant_dom_format_bounds(DomEditInvocation* invocation,
                                      Item start_item,
                                      Item end_item, uint32_t* out_start,
                                      uint32_t* out_end) {
    DomText* text = invocation ? invocation->text : nullptr;
    if (!text) return false;
    const char* data = text->text ? text->text : "";
    int64_t cp_start = it2l(start_item), cp_end = it2l(end_item);
    if (cp_start < 0) cp_start = 0;
    if (cp_end < cp_start) cp_end = cp_start;
    *out_start = radiant_cp_to_u16(data, (uint32_t)cp_start);
    *out_end = radiant_cp_to_u16(data, (uint32_t)cp_end);
    return true;
}

RADIANT_C_API Item fn_radiant_dom_wrap_range(Item node_item, Item token_item,
                                             Item start_item, Item end_item,
                                             Item tag_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_WRAP_RANGE", nullptr);
    const char* tag = fn_to_cstr(tag_item);
    uint32_t start = 0, end = 0;
    if (!invocation || !tag || !radiant_dom_format_bounds(invocation, start_item,
                                                           end_item, &start, &end)) {
        return (Item){.item = b2it(0)};
    }
    return (Item){.item = b2it(dom_edit_wrap_range_u16(invocation, start, end, tag) ? 1 : 0)};
}

RADIANT_C_API Item fn_radiant_dom_unwrap_range(Item node_item, Item token_item,
                                               Item start_item, Item end_item,
                                               Item format_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_UNWRAP_RANGE", nullptr);
    DomElement* format = radiant_dom_element_from_item(format_item,
                                                       "DOM_UNWRAP_RANGE");
    uint32_t start = 0, end = 0;
    if (!invocation || !format || !radiant_dom_format_bounds(invocation, start_item,
                                                           end_item, &start, &end)) {
        return (Item){.item = b2it(0)};
    }
    return (Item){.item = b2it(dom_edit_unwrap_range_u16(
        invocation, start, end, format) ? 1 : 0)};
}

// insertHTML: the command formerly special-cased by the native bridge, now
// reached through the same package command path as every other command.
RADIANT_C_API Item fn_radiant_dom_insert_html(Item node_item, Item token_item,
                                              Item html_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_INSERT_HTML", nullptr);
    const char* html = fn_to_cstr(html_item);
    if (!invocation || !html) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(dom_edit_insert_html(invocation, html) ? 1 : 0)};
}

// F14.2: structural range replacement. The pending endpoints stay in the
// waist, so this Lambda-facing primitive needs only the host and payload.
RADIANT_C_API Item fn_radiant_dom_replace_dom_range(Item node_item,
                                                    Item token_item, Item text_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_REPLACE_DOM_RANGE", nullptr);
    const char* text = fn_to_cstr(text_item);
    if (!invocation || !text) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(dom_edit_replace_range(invocation, text) ? 1 : 0)};
}

RADIANT_C_API Item fn_radiant_dom_delete_dom_range(Item node_item, Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_DELETE_DOM_RANGE", nullptr);
    if (!invocation) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(dom_edit_delete_range(invocation) ? 1 : 0)};
}

RADIANT_C_API Item fn_radiant_dom_insert_paragraph(Item node_item, Item token_item,
                                                    Item source_item, Item tag_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_INSERT_PARAGRAPH", nullptr);
    DomElement* source = radiant_dom_element_from_item(source_item,
                                                        "DOM_INSERT_PARAGRAPH");
    const char* tag = fn_to_cstr(tag_item);
    if (!invocation || !source || !tag) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(dom_edit_insert_paragraph(
        invocation, source, tag) ? 1 : 0)};
}

// A package planner passes the exact two blocks it decided are compatible.
// The waist only validates document/host adjacency and moves their children.
RADIANT_C_API Item fn_radiant_dom_merge_adjacent_blocks(Item node_item,
                                                        Item token_item,
                                                        Item start_item,
                                                        Item end_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_MERGE_ADJACENT_BLOCKS", nullptr);
    DomElement* start_block = radiant_dom_element_from_item(
        start_item, "DOM_MERGE_ADJACENT_BLOCKS");
    DomElement* end_block = radiant_dom_element_from_item(
        end_item, "DOM_MERGE_ADJACENT_BLOCKS");
    if (!invocation || !start_block || !end_block) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(dom_edit_merge_adjacent_blocks(
        invocation, start_block, end_block) ? 1 : 0)};
}

RADIANT_C_API Item fn_radiant_dom_insert_line_break(Item node_item, Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_INSERT_LINE_BREAK", nullptr);
    if (!invocation) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(dom_edit_insert_line_break(invocation) ? 1 : 0)};
}

RADIANT_C_API Item fn_radiant_dom_select_edit_host(Item node_item,
                                                    Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_SELECT_HOST", nullptr);
    return (Item){.item = b2it(dom_edit_select_host(invocation) ? 1 : 0)};
}

extern "C" void radiant_key_intent_request(const char* name);

// F11: the template names an edit intent; native resolves it to a type and
// fills the payload. Epoch-reported, like the caret operation.
RADIANT_C_API Item fn_radiant_key_intent(Item node_item, Item name_item) {
    const char* name = fn_to_cstr(name_item);
    if (!name || !*name) return (Item){.item = b2it(0)};
    radiant_key_intent_request(name);
    return (Item){.item = b2it(1)};
}

RADIANT_C_API Item fn_radiant_hover_index(Item node_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "HOVER_INDEX", &elem);
    if (!state || !elem) return ItemNull;
    return radiant_int_item((int64_t)form_control_get_hover_index(state, (View*)elem));
}

RADIANT_C_API Item fn_radiant_set_hover_index(Item node_item, Item index_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "SET_HOVER_INDEX", &elem);
    if (!state || !elem) return (Item){.item = b2it(0)};
    form_control_set_hover_index(state, (View*)elem, (int)it2l(index_item));
    return (Item){.item = b2it(1)};
}

RADIANT_C_API Item fn_radiant_caret_surface(Item node_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "CARET_SURFACE", &elem);
    if (!state) return ItemNull;
    int kind = editing_controller_caret_surface_kind(state);
    if (kind == 1) return radiant_string_item("text");
    if (kind == 2) return radiant_string_item("rich");
    if (kind == 3) return radiant_string_item("textarea");
    return ItemNull;
}

RADIANT_C_API Item fn_radiant_caret_operation(Item node_item, Item op_item,
                                              Item extend_item) {
    const char* op = fn_to_cstr(op_item);
    if (!op || !*op) return (Item){.item = b2it(0)};
    radiant_caret_operation_request(op, is_truthy(extend_item));
    return (Item){.item = b2it(1)};
}

// The package maps a primary press to a named selection operation. The event
// path below resolves the point and applies it after the behavior hook returns.
RADIANT_C_API Item fn_radiant_pointer_selection(Item node_item, Item op_item) {
    if (!radiant_dom_node_from_item(node_item, "POINTER_SELECTION")) {
        return (Item){.item = b2it(0)};
    }
    const char* op = fn_to_cstr(op_item);
    if (!op || !*op) return (Item){.item = b2it(0)};
    radiant_pointer_selection_request(op);
    return (Item){.item = b2it(1)};
}

// ESO48: key choice stays in the package; native resolves the live scrollport,
// range and geometry after this behavior-only request returns.
RADIANT_C_API Item fn_radiant_scroll_operation(Item node_item, Item op_item) {
    const char* op = fn_to_cstr(op_item);
    if (!op || !*op) return (Item){.item = b2it(0)};
    radiant_scroll_operation_request(op);
    return (Item){.item = b2it(1)};
}

// F10: the context-menu waist. The template names the target and the enable
// mask; the popup position comes from the right click native already resolved,
// so physical pixels never reach policy.
RADIANT_C_API Item fn_radiant_open_context_menu(Item node_item, Item mask_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "OPEN_CONTEXT_MENU", &elem);
    if (!state || !elem) return (Item){.item = b2it(0)};
    int64_t mask = it2l(mask_item);
    if (mask < 0) mask = 0;
    bool ok = context_menu_open_pending(state, (View*)elem, (uint32_t)mask);
    return (Item){.item = b2it(ok ? 1 : 0)};
}

RADIANT_C_API Item fn_radiant_close_context_menu(Item node_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "CLOSE_CONTEXT_MENU", &elem);
    if (!state) return (Item){.item = b2it(0)};
    context_menu_close(state);
    return (Item){.item = b2it(1)};
}

// The element the in-flight right click landed on, or the target of an already
// open menu. Resolving the hit is mechanism; deciding what it deserves is not.
RADIANT_C_API Item fn_radiant_context_menu_target(Item node_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "CONTEXT_MENU_TARGET", &elem);
    if (!state) return ItemNull;
    View* target = state->pending_context_menu_target
        ? state->pending_context_menu_target : state->context_menu_target;
    if (!target || !target->is_element()) return ItemNull;
    return radiant_dom_wrap_node((void*)target);   // View is the DomNode
}

// Clipboard text, for the paste enable rule. Read-only: the clipboard write
// side stays native with the cut/copy execution.
RADIANT_C_API Item fn_radiant_clipboard_text() {
    const char* clip = clipboard_get_text();
    if (!clip || !*clip) return ItemNull;
    return radiant_string_item(clip);
}

RADIANT_C_API Item fn_radiant_clipboard_read() {
    char* html = nullptr;
    char* text = nullptr;
    char* image = nullptr;
    clipboard_store_read_snapshot(&html, &text, &image);
    // one owned platform snapshot; root the result across string allocations (D6.3.3).
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_obj_new());
    radiant_rooted_obj_set(result, "html", html ? radiant_string_item(html) : ItemNull);
    radiant_rooted_obj_set(result, "text", text ? radiant_string_item(text) : ItemNull);
    radiant_rooted_obj_set(result, "image", image ? radiant_string_item(image) : ItemNull);
    mem_free(html);
    mem_free(text);
    mem_free(image);
    return result.get();
}

RADIANT_C_API Item fn_radiant_clipboard_write(Item text) {
    if (get_type_id(text) != LMD_TYPE_STRING) return (Item){.item = b2it(0)};
    // the platform clipboard consumes terminated text; reject embedded NUL instead of truncating.
    String* value = text.get_string();
    if (memchr(value->chars, 0, value->len)) return (Item){.item = b2it(0)};
    clipboard_copy_text(value->chars);
    return (Item){.item = b2it(1)};
}

// The package chooses whether a selection is copied, cut, or represented as
// rich/plain text.  These capability-scoped helpers only serialize the live
// DOM Selection and reach the platform clipboard mechanism (D10.2.1).
RADIANT_C_API Item fn_radiant_dom_edit_selection_text(Item node_item,
                                                      Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_SELECTION_TEXT", nullptr);
    if (!invocation || !invocation->state) return ItemNull;
    Arena* arena = mem_arena_create(nullptr, MEM_ROLE_TEMP, "edit.selection_text");
    if (!arena) return ItemNull;
    size_t length = 0;
    char* value = state_store_extract_selection_text(invocation->state, arena, &length);
    Item result = value ? Item{.item = s2it(heap_create_name(value, length))} : ItemNull;
    arena_destroy(arena);
    return result;
}

RADIANT_C_API Item fn_radiant_dom_edit_selection_html(Item node_item,
                                                      Item token_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_SELECTION_HTML", nullptr);
    if (!invocation || !invocation->state) return ItemNull;
    Arena* arena = mem_arena_create(nullptr, MEM_ROLE_TEMP, "edit.selection_html");
    if (!arena) return ItemNull;
    char* value = state_store_extract_selection_html(invocation->state, arena);
    Item result = value ? radiant_string_item(value) : ItemNull;
    arena_destroy(arena);
    return result;
}

RADIANT_C_API Item fn_radiant_dom_edit_clipboard_write(Item node_item,
                                                       Item token_item,
                                                       Item html_item,
                                                       Item text_item) {
    DomEditInvocation* invocation = radiant_dom_edit_invocation(
        node_item, token_item, "DOM_EDIT_CLIPBOARD_WRITE", nullptr);
    if (!invocation) return radiant_bool_item(false);
    const char* html = fn_to_cstr(html_item);
    const char* text = fn_to_cstr(text_item);
    if ((!text || !text[0]) && (!html || !html[0])) return radiant_bool_item(false);
    if (html && html[0]) clipboard_copy_rich(html, text ? text : "");
    else clipboard_copy_text(text);
    return radiant_bool_item(true);
}

// F2b/#4: the password reveal window. Which control reveals, what gets revealed
// and when are the template's call; this only converts the codepoint range it
// names into the byte window the renderer masks against. An empty or inverted
// range clears, which is how the template says "mask everything".
RADIANT_C_API Item fn_radiant_set_password_reveal(Item node_item, Item start_item,
                                                  Item end_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "SET_PASSWORD_REVEAL", &elem);
    if (!state || !elem || !tc_is_text_control(elem)) return (Item){.item = b2it(0)};
    uint32_t len = 0;
    const char* buf = radiant_tc_buffer(elem, &len);
    if (!buf) return (Item){.item = b2it(0)};

    int64_t cp_start = it2l(start_item), cp_end = it2l(end_item);
    if (cp_start < 0) cp_start = 0;
    if (cp_end <= cp_start) {
        form_control_password_reveal_clear(state, (View*)elem);
        return (Item){.item = b2it(1)};
    }
    size_t b_start = str_utf8_char_to_byte(buf, len, (size_t)cp_start);
    size_t b_end = str_utf8_char_to_byte(buf, len, (size_t)cp_end);
    if (b_start == STR_NPOS || b_start > len) b_start = len;
    if (b_end == STR_NPOS || b_end > len) b_end = len;
    form_control_password_reveal_set(state, (View*)elem,
                                     (uint32_t)b_start, (uint32_t)b_end);
    return (Item){.item = b2it(1)};
}

RADIANT_C_API Item fn_radiant_replace_range(Item node_item, Item start_item,
                                            Item end_item, Item text_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "REPLACE_RANGE", &elem);
    if (!state || !elem) return (Item){.item = b2it(0)};
    if (!tc_is_text_control(elem)) {
        log_error("JUBE_RADIANT_REPLACE_RANGE: <%s> is not a text control",
                  elem->tag_name() ? elem->tag_name() : "?");
        return (Item){.item = b2it(0)};
    }
    uint32_t len = 0;
    const char* buf = radiant_tc_buffer(elem, &len);
    if (!buf) return (Item){.item = b2it(0)};

    int64_t cp_start = it2l(start_item), cp_end = it2l(end_item);
    if (cp_start < 0) cp_start = 0;
    if (cp_end < cp_start) cp_end = cp_start;
    size_t b_start = str_utf8_char_to_byte(buf, len, (size_t)cp_start);
    size_t b_end = str_utf8_char_to_byte(buf, len, (size_t)cp_end);
    // A codepoint index past the end clamps to the end rather than failing:
    // a template computing `len(value)` as an end offset is asking for exactly
    // that, and STR_NPOS would otherwise splice at a garbage offset.
    if (b_start == STR_NPOS || b_start > len) b_start = len;
    if (b_end == STR_NPOS || b_end > len) b_end = len;

    const char* repl = fn_to_cstr(text_item);
    if (!repl) repl = "";
    uint32_t repl_len = (uint32_t)strlen(repl);
    // A collapsed range with nothing to insert changes no bytes; treating it as
    // a splice would raise the epoch and manufacture an `input` event.
    if (b_start == b_end && repl_len == 0) return (Item){.item = b2it(1)};
    bool ok = te_replace_byte_range_no_events(
        elem, state, (View*)elem, (uint32_t)b_start, (uint32_t)b_end,
        repl, repl_len);
    if (ok) g_radiant_splice_epoch++;
    return (Item){.item = b2it(ok ? 1 : 0)};
}

// ---- change-on-blur (ESO42) ------------------------------------------------
//
// The value as it stood when the control gained focus. The snapshot itself is
// engine mechanism (te_focus_capture_value); what a template does with it —
// deciding whether the value was committed — is the policy.
RADIANT_C_API Item fn_radiant_value_at_focus(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "VALUE_AT_FOCUS");
    FormControlProp* f = elem ? elem->form_control() : nullptr;
    const char* value = f ? form_control_get_focus_value(f->state_ref, static_cast<View*>(elem)) : nullptr;
    return value ? radiant_string_item(value) : ItemNull;
}

// Counts change requests. The engine samples it across the commit hook so the
// template can answer "the value was committed" without dispatching the event
// itself — native still fires `change`, which is what keeps it ahead of `blur`
// and keeps the state machine's DISPATCH_CHANGE observation intact.
static uint64_t g_radiant_change_request_epoch = 0;

extern "C" uint64_t radiant_change_request_epoch(void) {
    return g_radiant_change_request_epoch;
}

RADIANT_C_API Item fn_radiant_request_change(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "REQUEST_CHANGE");
    if (!elem) return (Item){.item = b2it(0)};
    g_radiant_change_request_epoch++;
    return (Item){.item = b2it(1)};
}

static Item radiant_request_frame(Item owner, Item event_name, bool coalesce) {
    DomElement* elem = radiant_dom_element_from_item(owner, "REQUEST_FRAME");
    const char* name = get_type_id(event_name) == LMD_TYPE_STRING ? fn_to_cstr(event_name) : nullptr;
    uint64_t token = elem && name && *name && radiant_host_api && radiant_host_api->dom_catalog
        ? (coalesce ? radiant_host_api->dom_catalog->frame_request_once_native(elem, name)
                    : radiant_host_api->dom_catalog->frame_request_native(elem, name)) : 0;
    return (Item){.item = i2it((int64_t)token)};
}

RADIANT_C_API Item fn_radiant_request_frame(Item owner, Item event_name) {
    return radiant_request_frame(owner, event_name, false);
}

static Item radiant_request_frame_once(Item owner, Item event_name) {
    return radiant_request_frame(owner, event_name, true);
}

RADIANT_C_API Item fn_radiant_cancel_frame(Item owner, Item token) {
    DomElement* elem = radiant_dom_element_from_item(owner, "CANCEL_FRAME");
    int64_t id = get_type_id(token) == LMD_TYPE_INT ? it2i(token) : 0;
    bool cancelled = elem && id > 0 && radiant_host_api && radiant_host_api->dom_catalog &&
        radiant_host_api->dom_catalog->frame_cancel_native(elem, (uint64_t)id);
    return (Item){.item = b2it(cancelled)};
}

RADIANT_C_API Item fn_radiant_watch_window(Item owner, Item event_name, Item enabled) {
    DomElement* elem = radiant_dom_element_from_item(owner, "WATCH_WINDOW");
    const char* name = get_type_id(event_name) == LMD_TYPE_STRING ? fn_to_cstr(event_name) : nullptr;
    bool watched = elem && name && *name && get_type_id(enabled) == LMD_TYPE_BOOL &&
        radiant_host_api && radiant_host_api->dom_catalog &&
        radiant_host_api->dom_catalog->window_watch_native(elem, name, enabled.item == ITEM_TRUE);
    return (Item){.item = b2it(watched)};
}

RADIANT_C_API Item fn_radiant_history_traverse(Item owner, Item delta) {
    DomElement* elem = radiant_dom_element_from_item(owner, "HISTORY_TRAVERSE");
    int64_t amount = get_type_id(delta) == LMD_TYPE_INT ? it2i(delta) : 0;
    bool traversed = elem && amount >= INT32_MIN && amount <= INT32_MAX && amount != 0 &&
        radiant_host_api && radiant_host_api->dom_catalog &&
        radiant_host_api->dom_catalog->history_traverse_native(elem, (int)amount);
    return (Item){.item = b2it(traversed)};
}

RADIANT_C_API Item fn_radiant_viewport_size(Item owner) {
    DomElement* elem = radiant_dom_element_from_item(owner, "VIEWPORT_SIZE");
    DomDocument* doc = elem ? elem->doc : nullptr;
    UiContext* uicon = doc ? static_cast<UiContext*>(doc->js.host_ui_context) : nullptr;
    if (!doc || !doc->view_tree || !uicon || doc->embedding_document) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_obj_new());
    radiant_rooted_obj_set(result, "width", radiant_float_item(
        doc->viewport.width > 0 ? doc->viewport.width : uicon->viewport_width));
    radiant_rooted_obj_set(result, "height", radiant_float_item(
        doc->viewport.height > 0 ? doc->viewport.height : uicon->viewport_height));
    return result.get();
}

// Range geometry for the ARIA value mirrors (F7). `value` is the *computed*
// value, not the normalized 0..1 the engine stores, because that is what
// aria-valuenow reports. All three return null on a control that is not a
// range, which is how the template tells the two cases apart.
static Item radiant_range_field(Item node_item, const char* op, int which) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, op, &elem);
    FormControlProp* f = elem ? elem->form_control() : nullptr;
    if (!state || !f || f->control_type != FORM_CONTROL_RANGE) return ItemNull;
    if (which == 1) return radiant_float_item((double)f->range_min);
    if (which == 2) return radiant_float_item((double)f->range_max);
    float normalized = form_control_get_range_value(state, (View*)elem);
    return radiant_float_item(
        (double)(f->range_min + (f->range_max - f->range_min) * normalized));
}

RADIANT_C_API Item fn_radiant_range_value(Item n) { return radiant_range_field(n, "RANGE_VALUE", 0); }
RADIANT_C_API Item fn_radiant_range_min(Item n) { return radiant_range_field(n, "RANGE_MIN", 1); }
RADIANT_C_API Item fn_radiant_range_max(Item n) { return radiant_range_field(n, "RANGE_MAX", 2); }

// ---- input value operations (F20, ES30) ------------------------------------
//
// The package names a value-changing operation; the HTML value algorithm and
// every write it implies stay here. Same seam as caret_operation and
// scroll_operation: policy chooses "which key means step up", mechanism owns
// min/max/step resolution, the value sanitizer, the painted slider position and
// the mutation notice. No key, modifier or element table crosses into this.
//
// radiant_input_value.cpp already implements HTML's value algorithms for every
// input value state (it backs valueAsNumber/stepUp/stepDown), so this reuses
// them rather than growing a second stepper for the keyboard path.

// The value this input currently shows. A text control keeps it in the edit
// buffer, everything else in the input value store; reading the wrong one is
// how a step computes from a stale number.
static const char* radiant_input_current_value(DomElement* elem) {
    if (elem && tc_is_text_control(elem)) {
        // Textarea defaults are child text and must be materialized before a state read.
        tc_ensure_init(elem);
        FormControlProp* f = elem->form_control();
        if (f && f->current_value) return f->current_value;
    }
    return radiant_input_live_value(elem);
}

// A range control paints from a *normalized* 0..1 position held in view state,
// while its value state is the ordinary input live value. Both are the same
// number in two representations, so a commit that writes one without the other
// leaves the thumb and the submitted value disagreeing -- which is what made
// JS stepUp() move the value but never the thumb.
static void radiant_input_sync_range_position(DomElement* elem, DocState* state,
                                              const char* value) {
    FormControlProp* f = elem ? elem->form_control() : nullptr;
    if (!f || f->control_type != FORM_CONTROL_RANGE || !state) return;
    float span = f->range_max - f->range_min;
    if (!(span > 0.0f)) return;
    double number = 0.0;
    if (!radiant_input_value_as_number("range", value ? value : "", &number)) return;
    form_control_set_range_value(state, (View*)elem,
                                 (float)((number - (double)f->range_min) / (double)span));
}

// One commit point for every package-driven input value write: sanitize through
// the value state, refresh the display pointer the renderer reads, move the
// slider position, and publish the control-value mutation so layout/paint and
// the observers see it. Callers supply a value the value algorithm produced.
static bool radiant_input_commit_value(DomElement* elem, DocState* state,
                                       const char* value) {
    if (!elem || !radiant_input_set_live_value(elem, value)) return false;
    // Copy out of the value store before writing: the two writers below own
    // different allocations, and passing one store's buffer into the other is
    // the aliasing bug this ordering would otherwise invite.
    char committed[128];
    snprintf(committed, sizeof(committed), "%s", radiant_input_live_value(elem));
    // A spinner is a text control: its value *is* the edit buffer, and
    // tc_set_value is the only writer that replaces it, collapses the selection
    // and refreshes the pointer the renderer paints from. Writing the live-value
    // store alone stepped `input.value` while the field on screen and the
    // submitted entry both kept the old text.
    if (tc_is_text_control(elem)) {
        tc_set_value(elem, committed, strlen(committed));
    } else if (elem->form_storage()) {
        // the view borrows document-owned storage, never the commit's stack buffer.
        elem->form_storage()->value = radiant_input_live_value(elem);
    }
    radiant_input_sync_range_position(elem, state, committed);
    dom_notify_mutation(DOM_JS_MUTATION_CONTROL_VALUE, (void*)elem, (void*)elem->parent);
    return true;
}

// HTML's "step" for a keyboard page operation is deliberately coarser than one
// step. Browsers use max(step, span/10) so a 0..100 slider pages by 10 rather
// than by 1; expressing it as a step multiplier keeps the arithmetic inside the
// spec algorithm instead of duplicating it here.
static int radiant_input_page_step_count(DomElement* elem) {
    FormControlProp* f = elem ? elem->form_control() : nullptr;
    if (!f || f->control_type != FORM_CONTROL_RANGE) return 10;
    float span = f->range_max - f->range_min;
    float step = f->range_step > 0.0f ? f->range_step : 1.0f;
    if (!(span > 0.0f)) return 10;
    int count = (int)(span / 10.0f / step);   // INT_CAST_OK: step multiplier, not a layout dimension
    return count > 1 ? count : 1;
}

// The bound a "toMinimum"/"toMaximum" operation lands on. min/max are content
// attributes for every value state; a range additionally has resolved defaults
// (0 and 100) that layout already computed, so a slider with no attributes
// still has both ends.
static bool radiant_input_bound_value(DomElement* elem, bool maximum,
                                      char* out, size_t out_size) {
    const char* type = elem->get_attribute("type");
    const char* attr = elem->get_attribute(maximum ? "max" : "min");
    double bound = 0.0;
    // A malformed min/max is "absent" per HTML, so it must not be copied through
    // as text; parsing it here is what makes that the same answer as no attribute.
    if (attr && *attr && radiant_input_value_as_number(type, attr, &bound)) {
        return radiant_input_value_from_number(type, bound, out, out_size);
    }
    FormControlProp* f = elem->form_control();
    if (!f || f->control_type != FORM_CONTROL_RANGE) return false;
    return radiant_input_value_from_number(
        "range", (double)(maximum ? f->range_max : f->range_min), out, out_size);
}

RADIANT_C_API Item fn_radiant_input_operation(Item node_item, Item op_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "INPUT_OPERATION", &elem);
    const char* op = fn_to_cstr(op_item);
    if (!state || !elem || !op || !*op) return (Item){.item = b2it(0)};
    // A disabled or read-only control has no value operation at all; refusing
    // here rather than in the template keeps the guard on the write, where a
    // future caller cannot forget it.
    if (form_control_is_disabled(state, (View*)elem)) return (Item){.item = b2it(0)};

    char stepped[128];
    bool ok = false;
    if (strcmp(op, "toMinimum") == 0 || strcmp(op, "toMaximum") == 0) {
        ok = radiant_input_bound_value(elem, strcmp(op, "toMaximum") == 0,
                                       stepped, sizeof(stepped));
    } else {
        int count = 0;
        if (strcmp(op, "stepUp") == 0) count = 1;
        else if (strcmp(op, "stepDown") == 0) count = -1;
        else if (strcmp(op, "pageUp") == 0) count = radiant_input_page_step_count(elem);
        else if (strcmp(op, "pageDown") == 0) count = -radiant_input_page_step_count(elem);
        else {
            log_error("JUBE_RADIANT_INPUT_OPERATION: unknown operation '%s'", op);
            return (Item){.item = b2it(0)};
        }
        ok = radiant_input_value_step(elem->get_attribute("type"),
                                      radiant_input_current_value(elem),
                                      elem->get_attribute("min"),
                                      elem->get_attribute("max"),
                                      elem->get_attribute("step"),
                                      count, stepped, sizeof(stepped));
    }
    if (!ok) return (Item){.item = b2it(0)};
    // Report whether the value actually moved: a slider already at its maximum
    // must not report a change, or the template fires input/change per keypress
    // for a value that never moved.
    const char* before = radiant_input_current_value(elem);
    bool unchanged = before && strcmp(before, stepped) == 0;
    if (unchanged) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(radiant_input_commit_value(elem, state, stepped) ? 1 : 0)};
}

// Pointer capture for a package-driven drag gesture (F20).
//
// A slider thumb, and any widget like it, needs the pointer stream between
// press and release. Routing that through `mousemove` would put the whole
// document's behavior dispatch on the per-frame path, which is exactly what the
// ES5 hot-path guard exists to prevent. So the package asks for capture once,
// on the press it already claimed, and native delivers the bounded
// `pointerdrag` / `pointerdragend` pair to that one element until the button
// comes up. Mechanism only: no element kind, no geometry, no policy.
RADIANT_C_API Item fn_radiant_capture_pointer(Item node_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "CAPTURE_POINTER", &elem);
    if (!state || !elem) return (Item){.item = b2it(0)};
    DragTransitionArgs args = { .target = (View*)elem, .dragging = true };
    return (Item){.item = b2it(drag_transition(state, DRAG_TRANSITION_SET_STATE, &args) ? 1 : 0)};
}

// The canvas element and (H, W, 4) ubyte array of an upload; the array is borrowed for the
// call only (D5.5.2), so the caller copies before returning.
static ArrayNum* radiant_canvas_upload_args(Item node_item, Item pixels_item, DomElement** element,
                                            int64_t* shape, int64_t* strides) {
    *element = (DomElement*)radiant_dom_unwrap_node(node_item);
    if (!*element || (*element)->tag() != MARKUP_NAME_CANVAS ||
        get_type_id(pixels_item) != LMD_TYPE_ARRAY_NUM) {
        log_error("CANVAS_UPLOAD: expected a canvas and RGBA numeric array");
        return nullptr;
    }
    ArrayNum* array = pixels_item.array_num;
    if (array->get_elem_type() != ELEM_UINT8 ||
        array_num_get_shape_strides(array, shape, strides) != 3 ||
        shape[2] != 4 || shape[0] <= 0 || shape[1] <= 0 ||
        shape[0] > UINT32_MAX || shape[1] > UINT32_MAX) {
        log_error("CANVAS_UPLOAD: rejected RGBA8 shape, context, or allocation");
        return nullptr;
    }
    return array;
}

RADIANT_C_API Item fn_radiant_set_canvas_pixels(Item node_item, Item pixels_item) {
    RootFrame roots(2);
    Rooted<Item> node(roots, node_item);
    Rooted<Item> pixels(roots, pixels_item);
    DomElement* element = nullptr;
    int64_t shape[LAMBDA_ARRAY_NUM_MAX_NDIM], strides[LAMBDA_ARRAY_NUM_MAX_NDIM];
    ArrayNum* array = radiant_canvas_upload_args(node.get(), pixels.get(), &element, shape, strides);
    if (!array) return ItemError;
    const char* keys[]={"width","height"};
    bool resized=false;
    for (unsigned axis=0;axis<2;axis++) {
        char dimension[16];
        str_fmt(dimension,sizeof(dimension),"%u",(uint32_t)shape[1-axis]);
        const char* previous=element->get_attribute(keys[axis]);
        resized |= !previous || strcmp(previous,dimension)!=0;
    }
    if (!radiant_canvas_set_pixels(element,(const uint8_t*)array->data,
            (uint32_t)shape[1],(uint32_t)shape[0],strides)) {
        log_error("CANVAS_UPLOAD: rejected RGBA8 shape, context, or allocation");
        return ItemError;
    }
    // same-size uploads change only bitmap resources; attribute reconciliation would reflow the page.
    if (resized) dom_notify_mutation(DOM_JS_MUTATION_ATTRIBUTE,element,element->parent);
    return (Item){.item = b2it(1)};
}

// dom.set_canvas_pixels_rect(canvas, pixels, [x0, y0, x1, y1]) writes an (H, W, 4) ubyte array
// into the existing bitmap at the rectangle, whose size must be the array's; the other pixels
// stay and only the written area repaints when the canvas is placed simply (PE7).
RADIANT_C_API Item fn_radiant_set_canvas_pixels_rect(Item node_item, Item pixels_item, Item rect_item) {
    RootFrame roots(3);
    Rooted<Item> node(roots, node_item);
    Rooted<Item> pixels(roots, pixels_item);
    Rooted<Item> rect_value(roots, rect_item);
    DomElement* element = nullptr;
    int64_t shape[LAMBDA_ARRAY_NUM_MAX_NDIM], strides[LAMBDA_ARRAY_NUM_MAX_NDIM];
    ArrayNum* array = radiant_canvas_upload_args(node.get(), pixels.get(), &element, shape, strides);
    if (!array) return ItemError;
    PaintRect rect = {};
    if (!radiant_paint_rect_read(ItemReader(rect_value.get().to_const()), &rect) || rect.x0 < 0 || rect.y0 < 0 ||
        (int64_t)rect.x1 - rect.x0 != shape[1] || (int64_t)rect.y1 - rect.y0 != shape[0]) {
        log_error("CANVAS_UPLOAD: rect must be [x0, y0, x1, y1] matching the array's width and height");
        return ItemError;
    }
    if (!radiant_canvas_write_pixels(element, (const uint8_t*)array->data, (uint32_t)shape[1],
            (uint32_t)shape[0], strides, (uint32_t)rect.x0, (uint32_t)rect.y0)) {
        log_error("CANVAS_UPLOAD: rect lies outside the bitmap, or the canvas has a WebGL context");
        return ItemError;
    }
    return (Item){.item = b2it(1)};
}

// Pointer geometry for a range control: which value the given document-space
// point selects. The inverse of render_range's thumb placement, so it lives
// beside the renderer's constants rather than being reconstructed in Lambda
// from a hard-coded thumb size (DOM_Pkg: geometry is mechanism).
RADIANT_C_API Item fn_radiant_set_range_from_point(Item node_item, Item x_item, Item y_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "SET_RANGE_FROM_POINT", &elem);
    if (!state || !elem) return (Item){.item = b2it(0)};
    FormControlProp* f = elem->form_control();
    if (!f || f->control_type != FORM_CONTROL_RANGE) return (Item){.item = b2it(0)};
    if (form_control_is_disabled(state, (View*)elem)) return (Item){.item = b2it(0)};
    View* view = (View*)elem;
    if (!view->is_block()) return (Item){.item = b2it(0)};
    ViewBlock* block = lam::view_require_block(view);

    RdtLogicalPoint origin = view_geometry_local_to_block_document(
        view, {block->x, block->y});
    // render_range centres the thumb on the value, so the usable track is
    // shorter than the box by one thumb and the pointer addresses the thumb's
    // centre, not its left edge.
    float thumb = FormDefaults::RANGE_THUMB_SIZE;
    float track = block->width - thumb;
    if (!(track > 0.0f)) return (Item){.item = b2it(0)};
    float point_x = 0.0f;
    if (!radiant_item_to_float(x_item, &point_x)) return (Item){.item = b2it(0)};
    (void)y_item;   // a horizontal slider's value depends on x alone
    float fraction = (point_x - origin.x - thumb / 2.0f) / track;
    fraction = clamp_unit(fraction);

    double number = (double)f->range_min +
        (double)(f->range_max - f->range_min) * (double)fraction;
    // Snap to the control's step before committing: the value algorithm is the
    // only place that knows a step base, so a drag must not write between steps.
    double step = f->range_step > 0.0f ? (double)f->range_step : 1.0;
    double base = (double)f->range_min;
    number = base + step * (double)llround((number - base) / step);
    if (number < (double)f->range_min) number = (double)f->range_min;
    if (number > (double)f->range_max) number = (double)f->range_max;

    char text[128];
    if (!radiant_input_value_from_number("range", number, text, sizeof(text))) {
        return (Item){.item = b2it(0)};
    }
    const char* before = radiant_input_current_value(elem);
    if (before && strcmp(before, text) == 0) return (Item){.item = b2it(0)};
    return (Item){.item = b2it(radiant_input_commit_value(elem, state, text) ? 1 : 0)};
}

// ---- IME session (ES18/F7) -------------------------------------------------
//
// The preedit is document-scoped, so these take any node purely to find the
// document — the body, in practice, since that is where the session template
// matches. Writing it is what suppresses nothing else: the placeholder rule and
// the orphan cleanup are the template's policy, expressed through these.
// D10.2.1: the session is opaque; only the Lambda adapter reads its policy fields.
RADIANT_C_API Item fn_radiant_ime_session(Item node_item) {
    DocState* state = radiant_state_for_element(node_item, "IME_SESSION", nullptr);
    return state && state->input_method.session_rooted
        ? (Item){.item = state->input_method.session_root} : ItemNull;
}

RADIANT_C_API Item fn_radiant_set_ime_session(Item node_item, Item session) {
    DocState* state = radiant_state_for_element(node_item, "SET_IME_SESSION", nullptr);
    if (!state) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> value(roots, session);
    if (!roots.valid()) return ItemNull;
    if (!state->input_method.session_rooted) {
        state->input_method.session_root = ItemNull.item;
        if (!heap_try_register_gc_root(&state->input_method.session_root)) return ItemNull;
        state->input_method.session_rooted = true;
    }
    state->input_method.session_root = value.get().item;
    return value.get();
}

RADIANT_C_API Item fn_radiant_ime_status(Item node_item) {
    DomElement* element = nullptr;
    DocState* state = radiant_state_for_element(node_item, "IME_STATUS", &element);
    if (!state) return ItemNull;
    UiContext* ui = static_cast<UiContext*>(element->doc->js.host_ui_context);
    DomElement* target = input_method_target(state);
    Rect popup_cell = {};
    if (ui && state->input_method.visible) input_method_popup_row_rect(ui, state, -1, &popup_cell);
    RootFrame roots(2);
    Rooted<Item> result(roots, radiant_obj_new());
    Rooted<Item> target_value(roots, target ? radiant_dom_wrap_node(target) : ItemNull);
    radiant_rooted_obj_set(result, "target", target_value.get());
    radiant_rooted_obj_set(result, "active", radiant_bool_item(state->editing.composition.active));
    radiant_rooted_obj_set(result, "scripted", radiant_bool_item(state->editing.composition.scripted));
    radiant_rooted_obj_set(result, "enabled", radiant_bool_item(ui && ui->chinese_ime_enabled));
    radiant_rooted_obj_set(result, "candidate_columns", radiant_int_item(state->input_method.columns));
    return result.get();
}

RADIANT_C_API Item fn_radiant_compose(Item node, Item phase, Item text, Item caret) {
    DomElement* target = radiant_dom_element_from_item(node, "COMPOSE");
    int64_t offset = get_type_id(caret) == LMD_TYPE_INT ? it2i(caret) : -1;
    bool valid = target && get_type_id(phase) == LMD_TYPE_STRING &&
        get_type_id(text) == LMD_TYPE_STRING && offset >= 0 && offset <= UINT32_MAX;
    return radiant_bool_item(valid && input_method_queue(target, fn_to_cstr(phase),
        fn_to_cstr(text), (uint32_t)offset));
}

RADIANT_C_API Item fn_radiant_ime_popup(Item node, Item frame, Item mode) {
    DomElement* element = radiant_dom_element_from_item(node, "IME_POPUP");
    UiContext* ui = element ? static_cast<UiContext*>(element->doc->js.host_ui_context) : nullptr;
    return radiant_bool_item(element && get_type_id(mode) == LMD_TYPE_STRING &&
        input_method_popup(ui, element, frame, fn_to_cstr(mode)));
}

RADIANT_C_API Item fn_radiant_set_chinese_ime(Item node, Item enabled) {
    DomElement* element = radiant_dom_element_from_item(node, "SET_CHINESE_IME");
    UiContext* ui = element ? static_cast<UiContext*>(element->doc->js.host_ui_context) : nullptr;
    if (!ui || get_type_id(enabled) != LMD_TYPE_BOOL) return radiant_bool_item(false);
    ui->chinese_ime_enabled = enabled.item == ITEM_TRUE;
    radiant_input_method_setting_changed(element);
    doc_state_mark_dirty(element->doc->state);
    return radiant_bool_item(true);
}

RADIANT_C_API Item fn_radiant_ime_preedit(Item node_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "IME_PREEDIT", &elem);
    if (!state || !elem) return ItemNull;
    const char* p = editing_composition_preedit(state, (View*)elem, nullptr, nullptr);
    return p ? radiant_string_item(p) : ItemNull;
}

RADIANT_C_API Item fn_radiant_set_ime_preedit(Item node_item, Item text_item,
                                              Item caret_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "SET_IME_PREEDIT", &elem);
    if (!state || !elem) return (Item){.item = b2it(0)};
    const char* text = fn_to_cstr(text_item);
    int64_t caret = it2l(caret_item);
    if (caret < 0) caret = 0;
    editing_composition_set_preedit(state, (View*)elem, text,
                                    text ? (uint32_t)strlen(text) : 0,
                                    (uint32_t)caret);
    return (Item){.item = b2it(1)};
}

RADIANT_C_API Item fn_radiant_clear_ime_preedit(Item node_item) {
    DomElement* elem = nullptr;
    DocState* state = radiant_state_for_element(node_item, "CLEAR_IME_PREEDIT", &elem);
    if (!state) return (Item){.item = b2it(0)};
    editing_composition_clear_preedit(state);
    return (Item){.item = b2it(1)};
}

RADIANT_C_API Item fn_radiant_free(Item node_item) {
    DomNode* node = radiant_dom_node_from_item(node_item, "FREE");
    if (!node) return ItemNull;
    DomDocument* doc = radiant_dom_document_from_node(node);
    if (!doc) {
        log_error("JUBE_RADIANT_FREE: DOM node has no owning document");
        return ItemNull;
    }
    free_document(doc);
    return ItemNull;
}

RADIANT_C_API Item fn_radiant_layout(Item node_item) {
    DomNode* node = radiant_dom_node_from_item(node_item, "LAYOUT");
    if (!node) return radiant_bool_item(false);
    DomDocument* doc = radiant_dom_document_from_node(node);
    if (!doc || !doc->root) {
        log_error("JUBE_RADIANT_LAYOUT: DOM node has no owning root document");
        return radiant_bool_item(false);
    }

    int viewport_width = doc->viewport.width > 0 ? doc->viewport.width : 800;
    int viewport_height = doc->viewport.height > 0 ? doc->viewport.height : 600;
    RadiantLayoutResource* resource = radiant_layout_resource_for_document(doc, "LAYOUT");
    if (!resource) return radiant_bool_item(false);
    // View-tree font handles borrow allocations from UiContext, so retained
    // layouts must reuse the document resource until free_document tears down the tree.
    bool ok = radiant_layout_document(doc, &resource->ui_context,
                                      viewport_width, viewport_height, "LAYOUT");
    return radiant_bool_item(ok);
}

RADIANT_C_API Item fn_radiant_geomap_validate_layer(Item layer_item) {
    RootFrame roots(1); Rooted<Item> layer(roots, layer_item);
    ItemReader description(layer.get().to_const());
    if (!description.isElement()) return radiant_string_item("expected a layer element");
    GeoMapStyle style; char diagnostic[256];
    if (!geomap_style_compile(description.asElement(), &style, diagnostic, sizeof(diagnostic)))
        return radiant_string_item(diagnostic);
    geomap_style_destroy(&style);
    return ItemNull;
}

static Item radiant_geomap_paint_record(const GeoMapStyleResult& paint, unsigned dependencies) {
    RootFrame roots(1); Rooted<Item> result(roots, radiant_obj_new());
    radiant_rooted_obj_set(result, "visible", radiant_bool_item(paint.visible));
    radiant_rooted_obj_set(result, "alpha", radiant_int_item(paint.color.a));
    radiant_rooted_obj_set(result, "size", radiant_float_item(paint.size));
    radiant_rooted_obj_set(result, "warnings", radiant_int_item(paint.warnings));
    radiant_rooted_obj_set(result, "dependencies", radiant_int_item(dependencies));
    char color[8]; color_format_hex(paint.color.r, paint.color.g, paint.color.b, color);
    radiant_rooted_obj_set(result, "color", radiant_string_item(color));
    return result.get();
}

static Item radiant_geomap_evaluate(Item layer_item, Item feature_item, Item zoom_item, bool batch) {
    RootFrame roots(3); Rooted<Item> layer(roots, layer_item), feature(roots, feature_item);
    ItemReader description(layer.get().to_const()), features(feature.get().to_const()); double zoom;
    if (!description.isElement() || !item_try_to_double(zoom_item, &zoom) || !isfinite(zoom) ||
        (batch && (!features.isArray() || features.asArray().length() > 16384)))
        return radiant_string_item("invalid layer, zoom or feature batch");
    GeoMapStyle style; char diagnostic[256];
    if (!geomap_style_compile(description.asElement(), &style, diagnostic, sizeof(diagnostic)))
        return radiant_string_item(diagnostic);
    if (!batch) {
        GeoMapStyleResult paint;
        geomap_style_evaluate(&style, features, zoom, &paint);
        unsigned dependencies = style.dependencies;
        geomap_style_destroy(&style);
        return radiant_geomap_paint_record(paint, dependencies);
    }
    int64_t count = features.asArray().length();
    Rooted<Item> result(roots, radiant_array_new_item((int)count));
    // both borrowed inputs remain precisely rooted while result records allocate.
    for (int64_t i = 0; i < count; i++) {
        GeoMapStyleResult paint;
        geomap_style_evaluate(&style, features.asArray().get(i), zoom, &paint);
        Item record = radiant_geomap_paint_record(paint, style.dependencies);
        radiant_array_push_item(result.get(), record);
    }
    geomap_style_destroy(&style);
    return result.get();
}
RADIANT_C_API Item fn_radiant_geomap_eval_layer(Item layer, Item feature, Item zoom) {
    return radiant_geomap_evaluate(layer, feature, zoom, false);
}
RADIANT_C_API Item fn_radiant_geomap_eval_features(Item layer, Item features, Item zoom) {
    return radiant_geomap_evaluate(layer, features, zoom, true);
}

static Item radiant_geomap_field(Item value,const char* key) {
    if (get_type_id(value)==LMD_TYPE_VMAP) return vmap_get_by_str(value.vmap,key);
    ItemReader reader(value.to_const());
    return reader.isMap()?reader.asMap().get(key).item():ItemNull;
}
// snapshot metadata must leave the frame's Input before its final lease is released.
static Item radiant_geomap_copy(ItemReader reader,unsigned depth,unsigned* budget) {
    if (depth>64 || ++*budget>262144) return ItemError;
    double number;
    if (reader.isNull() || reader.isBool()) return reader.item();
    if (reader.isInt()) return radiant_int_item(reader.asInt());
    if (reader.isUInt64()) return box_uint64_value(reader.asUInt64());
    if (reader.isString()) return radiant_string_item_n(reader.asString()->chars,reader.asString()->len);
    if (item_try_to_double(reader.item(),&number)) return radiant_float_item(number);
    RootFrame roots(2);Rooted<Item> out(roots,ItemNull),child(roots,ItemNull);
    if (reader.isArray()) {
        int64_t count=reader.asArray().length();if (count>262144) return ItemError;
        out.set(radiant_array_new_item((int)count));
        for(int64_t i=0;i<count;i++) {
            child.set(radiant_geomap_copy(reader.asArray().get(i),depth+1,budget));
            if (get_type_id(child.get())==LMD_TYPE_ERROR) return child.get();
            radiant_array_push_item(out.get(),child.get());
        }
    } else if(reader.isMap()) {
        out.set(radiant_obj_new());MapReader map=reader.asMap();auto entries=map.entries();const char* key;ItemReader item;
        while(entries.next(&key,&item)) {
            child.set(radiant_geomap_copy(item,depth+1,budget));
            if(get_type_id(child.get())==LMD_TYPE_ERROR) return child.get();
            radiant_rooted_obj_set(out,key,child.get());
        }
    } else return ItemError;
    return out.get();
}
static Item radiant_geomap_record(const GeoMapShape* shape) {
    RootFrame roots(3);Rooted<Item> record(roots,radiant_obj_new()),feature(roots,ItemNull);
    unsigned budget=0;feature.set(radiant_geomap_copy(ItemReader(shape->feature.to_const()),0,&budget));
    if(get_type_id(feature.get())==LMD_TYPE_ERROR) return radiant_string_item("map feature metadata exceeds the JSON snapshot limits");
    radiant_rooted_obj_set(record,"source",radiant_string_item(shape->source));
    radiant_rooted_obj_set(record,"layer",radiant_string_item(shape->layer));
    Item type=radiant_geomap_field(feature.get(),"type");ItemReader tag(type.to_const());
    if (!tag.isString() || strcmp(tag.asString()->chars,"Feature")) {
        Rooted<Item> wrapper(roots,radiant_obj_new());
        radiant_rooted_obj_set(wrapper,"type",radiant_string_item("Feature"));
        radiant_rooted_obj_set(wrapper,"geometry",feature.get());
        radiant_rooted_obj_set(wrapper,"properties",radiant_obj_new());feature.set(wrapper.get());
    }
    radiant_rooted_obj_set(record,"feature",feature.get());
    Item id=radiant_geomap_field(feature.get(),"id");
    radiant_rooted_obj_set(record,"feature_id",id.item==ItemNull.item?radiant_int_item(shape->feature_index):id);
    radiant_rooted_obj_set(record,"geometry",radiant_geomap_field(feature.get(),"geometry"));
    return record.get();
}
static Item radiant_geomap_frame_value(const GeoMapFrame* frame) {
    if (!frame) return ItemNull;
    RootFrame roots(7);Rooted<Item> result(roots,radiant_obj_new()),paths(roots,ItemNull),index(roots,ItemNull),record(roots,ItemNull),node(roots,ItemNull),metadata(roots,ItemNull),camera(roots,radiant_obj_new());
    radiant_rooted_obj_set(result,"type",radiant_string_item("geomap-frame"));
    radiant_rooted_obj_set(result,"width",radiant_float_item(frame->camera.width));
    radiant_rooted_obj_set(result,"height",radiant_float_item(frame->camera.height));
    radiant_rooted_obj_set(result,"revision",radiant_int_item(frame->revision));
    node.set(radiant_array_new_item(2));
    radiant_array_push_item(node.get(),radiant_float_item(frame->camera.longitude));
    radiant_array_push_item(node.get(),radiant_float_item(frame->camera.latitude));
    radiant_rooted_obj_set(camera,"center",node.get());
    radiant_rooted_obj_set(camera,"zoom",radiant_float_item(frame->camera.zoom));
    radiant_rooted_obj_set(camera,"bearing",radiant_float_item(frame->camera.bearing));
    radiant_rooted_obj_set(camera,"width",radiant_float_item(frame->camera.width));
    radiant_rooted_obj_set(camera,"height",radiant_float_item(frame->camera.height));
    radiant_rooted_obj_set(result,"camera",camera.get());
    StrBuf* svg=geomap_frame_svg(frame);if (!svg) return ItemNull;
    radiant_rooted_obj_set(result,"svg",radiant_string_item(svg->str));strbuf_free(svg);
    paths.set(radiant_array_new_item(frame->shapes->length));
    int64_t previous_record=-1;
    for (int i=0;i<frame->shapes->length;i++) {
        const auto* shape=(const GeoMapShape*)frame->shapes->data[i];
        record.set(radiant_obj_new());
        if(shape->source) {
            if(shape->record!=previous_record) {
                metadata.set(radiant_geomap_record(shape));previous_record=shape->record;
                if(get_type_id(metadata.get())!=LMD_TYPE_VMAP) return metadata.get();
            }
            const char* keys[]={"source","layer","feature","feature_id","geometry"};
            for(const char* key:keys) radiant_rooted_obj_set(record,key,radiant_geomap_field(metadata.get(),key));
        }
        StrBuf* path=strbuf_new();if (!path) return ItemNull;
        RdtPath* expanded=rdt_path_new();RdtMatrix identity=rdt_matrix_identity();
        bool valid=expanded && render_path_append_transformed(expanded,shape->path,&identity) && render_path_append_svg(path,expanded,9);
        if(expanded) rdt_path_free(expanded);
        radiant_rooted_obj_set(record,"d",valid?radiant_string_item(path->str):ItemNull);strbuf_free(path);
        if(!valid) return ItemNull;
        radiant_rooted_obj_set(record,"stroke_width",radiant_float_item(shape->stroke_width));
        radiant_rooted_obj_set(record,"fill_rule",radiant_int_item(shape->rule));
        radiant_rooted_obj_set(record,"cap",radiant_int_item(shape->cap));
        radiant_rooted_obj_set(record,"join",radiant_int_item(shape->join));
        radiant_rooted_obj_set(record,"alpha",radiant_int_item(shape->color.a));
        radiant_rooted_obj_set(record,"record",radiant_int_item(shape->record));
        radiant_array_push_item(paths.get(),record.get());
    }
    radiant_rooted_obj_set(result,"paths",paths.get());
    index.set(radiant_array_new_item((int)frame->index_count));
    for(unsigned i=0;i<frame->index_count;i++) {
        const auto& entry=frame->index[i];node.set(radiant_array_new_item(7));
        double values[]={entry.left,entry.top,entry.right,entry.bottom,(double)entry.first,(double)entry.second,(double)entry.shape};
        for(double value:values) radiant_array_push_item(node.get(),radiant_float_item(value));
        radiant_array_push_item(index.get(),node.get());
    }
    radiant_rooted_obj_set(result,"index",index.get());return result.get();
}
RADIANT_C_API Item fn_radiant_geomap_plan(Item model_item,Item width_item,Item height_item) {
    RootFrame roots(1);Rooted<Item> model(roots,model_item);double width,height;
    if(get_type_id(model.get())!=LMD_TYPE_ELEMENT || !item_try_to_double(width_item,&width) || !item_try_to_double(height_item,&height)) return ItemNull;
    char diagnostic[256];GeoMapFrame* frame=geomap_plan(model.get().element,(float)width,(float)height,diagnostic,sizeof(diagnostic));
    if (!frame) return radiant_string_item(*diagnostic?diagnostic:"invalid frame viewport");
    Item result=radiant_geomap_frame_value(frame);geomap_frame_release(frame);return result;
}
RADIANT_C_API Item fn_radiant_local_point(Item node_item,Item x_item,Item y_item) {
    RootFrame roots(2);Rooted<Item> owner(roots,node_item),result(roots,ItemNull);
    DomNode* node=radiant_dom_node_from_item(owner.get(),"LOCAL_POINT");double x,y;float local_x,local_y;
    if(!node || !item_try_to_double(x_item,&x) || !item_try_to_double(y_item,&y) ||
        !view_client_to_local(static_cast<View*>(node),(float)x,(float)y,&local_x,&local_y)) return ItemNull;
    result.set(radiant_array_new_item(2));
    radiant_array_push_item(result.get(),radiant_float_item(local_x));radiant_array_push_item(result.get(),radiant_float_item(local_y));return result.get();
}
RADIANT_C_API Item fn_radiant_geomap_snapshot(Item node_item) {
    RootFrame roots(1);Rooted<Item> owner(roots,node_item);
    DomNode* node=radiant_dom_node_from_item(owner.get(),"GEOMAP_SNAPSHOT");
    GeoMapFrame* frame=node && node->is_element()?geomap_displayed_frame(node->as_element()):nullptr;
    geomap_frame_retain(frame);Item result=radiant_geomap_frame_value(frame);geomap_frame_release(frame);return result;
}
struct RadiantMapQuery {Rect box;bool rectangle;float radius;Item layers;};
static bool radiant_geomap_query_input(Item position,Item options,double width,double height,RadiantMapQuery* query) {
    *query={};query->layers=radiant_geomap_field(options,"layers");
    Item radius=radiant_geomap_field(options,"radius");double tolerance=0;
    if(radius.item!=ItemNull.item && (!item_try_to_double(radius,&tolerance) || !isfinite(tolerance) || tolerance<0 || tolerance>4096)) return false;
    query->radius=(float)tolerance;
    if(query->layers.item!=ItemNull.item && !ItemReader(query->layers.to_const()).isArray()) return false;
    ItemReader point(position.to_const());if(!point.isArray() || point.asArray().length()!=2) return false;
    double values[4];query->rectangle=point.asArray().get(0).isArray();
    if(query->rectangle) for(unsigned i=0;i<2;i++) {
        ItemReader corner=point.asArray().get(i);
        if(!corner.isArray() || corner.asArray().length()!=2) return false;
    }
    for(unsigned i=0;i<(query->rectangle?4u:2u);i++) {
        ItemReader value=query->rectangle?point.asArray().get(i/2).asArray().get(i%2):point.asArray().get(i);
        if(!item_try_to_double(value.item(),&values[i]) || !isfinite(values[i]) || fabs(values[i])>1048576) return false;
    }
    if(query->rectangle && (values[2]<values[0] || values[3]<values[1])) return false;
    float left=(float)values[0],top=(float)values[1],right=query->rectangle?(float)values[2]:left,bottom=query->rectangle?(float)values[3]:top;
    if(query->rectangle) {left=fmaxf(0,left);top=fmaxf(0,top);right=fminf((float)width,right);bottom=fminf((float)height,bottom);}
    query->box={left,top,right-left,bottom-top};return true;
}
static bool radiant_geomap_query_layer(Item layers,const char* layer) {
    if(layers.item==ItemNull.item) return true;
    ItemReader list(layers.to_const());
    for(int64_t i=0;i<list.asArray().length();i++) {
        ItemReader value=list.asArray().get(i);
        if(value.isString() && !strcmp(value.asString()->chars,layer)) return true;
    }
    return false;
}
static bool radiant_geomap_index_candidates(const GeoMapIndexNode* nodes,Item packed,unsigned count,int index,Rect query,
    ArrayList* candidates,unsigned shapes,unsigned* budget,unsigned depth=0) {
    if(depth>32 || index<0 || (unsigned)index>=count || ++*budget>count) return false;
    GeoMapIndexNode decoded={};
    if(!nodes) {
        ItemReader entry=ItemReader(packed.to_const()).asArray().get(index);
        if(!entry.isArray() || entry.asArray().length()!=7) return false;
        double values[7];
        for(unsigned j=0;j<7;j++) if(!item_try_to_double(entry.asArray().get(j).item(),&values[j]) || !isfinite(values[j]) ||
            fabs(values[j])>1e16 || (j>=4 && (values[j]!=floor(values[j]) || values[j]<-1 || values[j]>count))) return false;
        decoded={(float)values[0],(float)values[1],(float)values[2],(float)values[3],(int)values[4],(int)values[5],(int)values[6]};
    }
    const auto& node=nodes?nodes[index]:decoded;
    if(node.right<query.x || node.bottom<query.y || node.left>query.x+query.width || node.top>query.y+query.height) return true;
    if(node.shape>=0) return (unsigned)node.shape<shapes && arraylist_append(candidates,(void*)(uintptr_t)(node.shape+1));
    return radiant_geomap_index_candidates(nodes,packed,count,node.first,query,candidates,shapes,budget,depth+1) &&
        radiant_geomap_index_candidates(nodes,packed,count,node.second,query,candidates,shapes,budget,depth+1);
}
static int radiant_geomap_candidate_order(const void* a,const void* b) {
    uintptr_t first=(uintptr_t)*(void* const*)a,second=(uintptr_t)*(void* const*)b;
    return first>second?-1:first<second?1:0;
}
static Item radiant_geomap_query(Item frame_item,Item position,Item options,const GeoMapFrame* native) {
    RootFrame roots(5);Rooted<Item> frame(roots,frame_item),point(roots,position),settings(roots,options),result(roots,ItemNull),hit(roots,ItemNull);
    double width,height;Item paths=ItemNull,index=ItemNull;
    if(native) {width=native->camera.width;height=native->camera.height;}
    else {
        Item kind=radiant_geomap_field(frame.get(),"type");ItemReader tag(kind.to_const());
        if(!tag.isString() || strcmp(tag.asString()->chars,"geomap-frame") ||
            !item_try_to_double(radiant_geomap_field(frame.get(),"width"),&width) ||
            !item_try_to_double(radiant_geomap_field(frame.get(),"height"),&height)) return radiant_string_item("expected a map frame");
        paths=radiant_geomap_field(frame.get(),"paths");index=radiant_geomap_field(frame.get(),"index");
        if(!ItemReader(paths.to_const()).isArray() || !ItemReader(index.to_const()).isArray()) return radiant_string_item("invalid frame paths/index");
    }
    RadiantMapQuery query;
    if(!isfinite(width) || !isfinite(height) || width<=0 || height<=0 || width>1048576 || height>1048576 || !radiant_geomap_query_input(point.get(),settings.get(),width,height,&query)) return radiant_string_item("invalid map query point/rectangle or options");
    int64_t shape_length=native?native->shapes->length:ItemReader(paths.to_const()).asArray().length();
    int64_t index_length=native?native->index_count:ItemReader(index.to_const()).asArray().length();
    if(shape_length<0 || shape_length>262144 || index_length!=(shape_length?shape_length*2-1:0)) return radiant_string_item("frame query quota exceeded");
    unsigned shape_count=(unsigned)shape_length,index_count=(unsigned)index_length;
    result.set(radiant_array_new_item(0));
    if(!shape_count || query.box.width<0 || query.box.height<0 || query.box.x>width || query.box.y>height ||
        query.box.x+query.box.width<0 || query.box.y+query.box.height<0) return result.get();
    ArrayList* candidates=arraylist_new(16);bool valid=candidates!=nullptr;
    Rect broad={query.box.x-query.radius,query.box.y-query.radius,query.box.width+query.radius*2,query.box.height+query.radius*2};
    unsigned budget=0;int root=shape_count==1?0:(int)shape_count;
    if(valid) valid=radiant_geomap_index_candidates(native?native->index:nullptr,index,index_count,root,broad,candidates,shape_count,&budget);
    if(valid) {
        qsort(candidates->data,candidates->length,sizeof(void*),radiant_geomap_candidate_order);
        result.set(radiant_array_new_item(candidates->length));
    }
    int64_t last_record=-1;size_t path_bytes=0;
    for(int offset=0;valid && offset<candidates->length;offset++) {
        unsigned i=(unsigned)((uintptr_t)candidates->data[offset]-1);
        GeoMapShape decoded_shape={};const GeoMapShape* shape=native?(const GeoMapShape*)native->shapes->data[i]:&decoded_shape;
        Item record=native?ItemNull:ItemReader(paths.to_const()).asArray().get(i).item();
        if(!native) {
            Item source=radiant_geomap_field(record,"source"),layer=radiant_geomap_field(record,"layer"),d=radiant_geomap_field(record,"d");
            ItemReader sr(source.to_const()),lr(layer.to_const()),dr(d.to_const());
            if(!sr.isString()) continue;
            if(!lr.isString() || !dr.isString()) {valid=false;break;}
            // forged frame values cannot make a single indexed query parse unbounded path text.
            path_bytes+=dr.asString()->len;
            if(path_bytes>64u*1024u*1024u) {valid=false;break;}
            decoded_shape.source=sr.asString()->chars;decoded_shape.layer=lr.asString()->chars;
            double values[6];const char* keys[]={"stroke_width","fill_rule","cap","join","alpha","record"};
            for(unsigned j=0;j<6;j++) if(!item_try_to_double(radiant_geomap_field(record,keys[j]),&values[j]) || !isfinite(values[j])) {valid=false;break;}
            if(!valid) break;
            if(values[0]<-1 || values[0]>4096 || values[1]<0 || values[1]>1 || values[2]<0 || values[2]>2 ||
                values[3]<0 || values[3]>2 || values[4]<0 || values[4]>255 || values[5]<0 || values[5]>1048576 ||
                values[1]!=floor(values[1]) || values[2]!=floor(values[2]) || values[3]!=floor(values[3]) ||
                values[4]!=floor(values[4]) || values[5]!=floor(values[5])) {valid=false;break;}
            decoded_shape.stroke_width=(float)values[0];decoded_shape.rule=(RdtFillRule)(int)values[1];
            decoded_shape.cap=(RdtStrokeCap)(int)values[2];decoded_shape.join=(RdtStrokeJoin)(int)values[3];
            decoded_shape.color.a=(uint8_t)values[4];decoded_shape.record=(int64_t)values[5];
            decoded_shape.path=svg_parse_path_d(dr.asString()->chars);
            if(!decoded_shape.path) {valid=false;break;}
        }
        if(shape->source && shape->record!=last_record && radiant_geomap_query_layer(query.layers,shape->layer) &&
            geomap_shape_hit(shape,query.box,query.rectangle,query.radius)) {
            hit.set(native?radiant_geomap_record(shape):radiant_obj_new());
            if(!native) {
                const char* keys[]={"source","layer","feature","feature_id","geometry"};
                for(const char* key:keys) radiant_rooted_obj_set(hit,key,radiant_geomap_field(record,key));
            }
            if(get_type_id(hit.get())!=LMD_TYPE_VMAP) {
                if(decoded_shape.path) rdt_path_free(decoded_shape.path);
                if(candidates) arraylist_free(candidates);return hit.get();
            }
            radiant_array_push_item(result.get(),hit.get());last_record=shape->record;
        }
        if(decoded_shape.path) rdt_path_free(decoded_shape.path);
    }
    if(candidates) arraylist_free(candidates);
    return valid?result.get():radiant_string_item("invalid frame query index/path");
}
RADIANT_C_API Item fn_radiant_geomap_query_frame(Item frame,Item point,Item options) {
    return radiant_geomap_query(frame,point,options,nullptr);
}
RADIANT_C_API Item fn_radiant_geomap_query_displayed(Item node_item,Item point,Item options) {
    RootFrame roots(1);Rooted<Item> owner(roots,node_item);
    DomNode* node=radiant_dom_node_from_item(owner.get(),"GEOMAP_QUERY");
    GeoMapFrame* frame=node && node->is_element()?geomap_displayed_frame(node->as_element()):nullptr;
    if(!frame) return radiant_string_item("map viewport has no displayed frame");
    // result allocation can dispatch GC, but the lease owns all native source storage.
    geomap_frame_retain(frame);Item result=radiant_geomap_query(ItemNull,point,options,frame);geomap_frame_release(frame);return result;
}

RADIANT_C_API Item fn_radiant_geomap_svg(Item model_item, Item width_item, Item height_item) {
    RootFrame roots(1); Rooted<Item> model(roots, model_item);
    double width, height;
    ItemReader description(model.get().to_const());
    if (!description.isElement() || !description.asElement().hasTag("geomap") ||
        !item_try_to_double(width_item, &width) || !item_try_to_double(height_item, &height) ||
        !isfinite(width) || !isfinite(height) || width <= 0 || height <= 0 || width > 1048576 || height > 1048576)
        return ItemNull;
    StrBuf* svg = geomap_svg((Element*)model.get().element, (float)width, (float)height);
    if (!svg) return ItemNull;
    Item result = radiant_string_item(svg->str);
    strbuf_free(svg);
    return result;
}

RADIANT_C_API Item fn_radiant_render_svg(Item html_item, Item width_item, Item height_item) {
    if (get_type_id(html_item) != LMD_TYPE_STRING) return ItemNull;
    RootFrame source_roots(1);
    Rooted<Item> source(source_roots, html_item);
    // registered layout callbacks may collect while the transient document is built.
    lam::Temp<char> html_source(mem_strdup(fn_to_cstr(source.get()), MEM_CAT_RENDER));
    if (!html_source) return ItemNull;
    int viewport_width = 0;
    int viewport_height = 0;
    if (!radiant_item_to_int(width_item, &viewport_width) ||
        !radiant_item_to_int(height_item, &viewport_height) ||
        viewport_width <= 0 || viewport_height <= 0) {
        log_error("JUBE_RADIANT_RENDER_SVG: expected positive viewport dimensions, types=%d/%d values=%llu/%llu",
                  (int)get_type_id(width_item), (int)get_type_id(height_item),
                  (unsigned long long)width_item.item,
                  (unsigned long long)height_item.item);
        return ItemNull;
    }

    DomDocument* doc = radiant_load_html_source(html_source.get(), viewport_width,
                                                viewport_height, "RENDER_SVG");
    if (!doc) return ItemNull;

    UiContext uicon = {};
    if (ui_context_init(&uicon, true, 1.0f) != 0) {
        log_error("JUBE_RADIANT_RENDER_SVG: failed to initialize headless UI context");
        free_document(doc);
        return ItemNull;
    }
    if (!radiant_layout_document(doc, &uicon, viewport_width, viewport_height, "RENDER_SVG")) {
        ui_context_cleanup(&uicon);
        return ItemNull;
    }

    char* svg = render_view_tree_to_svg(&uicon, doc->view_tree->root,
                                        viewport_width, viewport_height, doc->state);
    Item result = radiant_string_item(svg);
    if (svg) mem_free(svg);
    // the render API owns the transient document through the UI context.
    ui_context_cleanup(&uicon);
    return result;
}

// Procedural output reuses the CLI's encoders and document/resource lifetime.
RADIANT_C_API Item fn_radiant_export_document(Item html_item, Item path_item, Item options_item) {
    RootFrame roots(4);
    Rooted<Item> html(roots, html_item), path(roots, path_item), options(roots, options_item), base(roots, ItemNull);
    if (get_type_id(html.get()) != LMD_TYPE_STRING || get_type_id(path.get()) != LMD_TYPE_STRING ||
        (get_type_id(options.get()) != LMD_TYPE_MAP && get_type_id(options.get()) != LMD_TYPE_VMAP))
        return radiant_string_item("render export: expected HTML source, destination path, and options map");
    double width = 800, height = 600, density = 1, device_scale = 1, quality = 85;
    const char* keys[] = {"width", "height", "scale", "device_scale", "quality"};
    double* values[] = {&width, &height, &density, &device_scale, &quality};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        Item value = radiant_obj_get(options.get(), keys[i]);
        if (value.item != ItemNull.item && (!item_try_to_double(value, values[i]) || !isfinite(*values[i]) || *values[i] <= 0))
            return radiant_string_item("render export: expected positive finite dimensions, density, and quality");
    }
    if (width != floor(width) || height != floor(height) || width > INT_MAX || height > INT_MAX ||
        !isfinite((float)density) || (float)density <= 0 || !isfinite((float)device_scale) || (float)device_scale <= 0 ||
        width * density * device_scale > INT_MAX || height * density * device_scale > INT_MAX ||
        quality != floor(quality) || quality > 100)
        return radiant_string_item("render export: invalid integral viewport, raster extent, or JPEG quality");
    Item format = radiant_obj_get(options.get(), "format");
    const char* kind = format.item == ItemNull.item ? nullptr : fn_to_cstr(format);
    RenderOutputKind output_kind;
    if (kind && strcmp(kind, "png") == 0) output_kind = RENDER_OUTPUT_PNG;
    else if (kind && (strcmp(kind, "jpeg") == 0 || strcmp(kind, "jpg") == 0)) output_kind = RENDER_OUTPUT_JPEG;
    else if (kind && strcmp(kind, "svg") == 0) output_kind = RENDER_OUTPUT_SVG;
    else if (kind && strcmp(kind, "pdf") == 0) output_kind = RENDER_OUTPUT_PDF;
    else return radiant_string_item("render export: format must be png, jpeg, svg, or pdf");
    Item pagination = radiant_obj_get(options.get(), "pagination");
    bool paged = get_type_id(pagination) == LMD_TYPE_BOOL && it2b(pagination);
    if (pagination.item != ItemNull.item && get_type_id(pagination) != LMD_TYPE_BOOL)
        return radiant_string_item("render export: pagination must be boolean");
    RenderPagedOptions paged_options = render_paged_options_default();
    const char* selection_keys[] = {"pages", "export_pages"};
    const char* selection_flags[] = {"--pages", "--export-pages"};
    lam::Temp<char> selections[2];
    bool has_page_options = false;
    for (size_t i = 0; i < sizeof(selection_keys) / sizeof(selection_keys[0]); i++) {
        Item value = radiant_obj_get(options.get(), selection_keys[i]);
        if (value.item == ItemNull.item) continue;
        if (get_type_id(value) != LMD_TYPE_STRING || memchr(value.get_chars(), 0, value.get_len()))
            return radiant_string_item("render export: pages/export_pages must be page selection strings");
        // retain selection bytes independently while layout calls back into Lambda.
        selections[i].reset(mem_strdup(value.get_chars(), MEM_CAT_RENDER));
        if (!selections[i]) return radiant_string_item("render export: page selection allocation failed");
        const char* error = nullptr;
        if (!render_paged_option_apply(&paged_options, selection_flags[i], selections[i].get(), &error))
            return radiant_string_item("render export: invalid page selection; expected all, none, or 1,3-5");
        has_page_options = true;
    }
    Item thumbnail = radiant_obj_get(options.get(), "thumbnail_page");
    if (thumbnail.item != ItemNull.item) {
        // fractional decimals must not round into a valid physical page index.
        int64_t number = 0;
        if (!lambda_item_to_int64_exact(thumbnail, &number) || number <= 0 || number > UINT32_MAX)
            return radiant_string_item("render export: thumbnail_page must be a positive physical page number");
        paged_options.thumbnail_page = (uint32_t)number; // INT_CAST_OK: validated one-based physical page index.
        has_page_options = true;
    }
    if (has_page_options && !paged)
        return radiant_string_item("render export: page options require pagination:true");
    if (paged_options.export_pages && output_kind != RENDER_OUTPUT_PDF)
        return radiant_string_item("render export: export_pages requires PDF output");
    if (paged_options.thumbnail_page && output_kind == RENDER_OUTPUT_PDF)
        return radiant_string_item("render export: thumbnail_page requires PNG, JPEG, or SVG output");
    Item source_format = radiant_obj_get(options.get(), "source_format");
    const char* syntax = get_type_id(source_format) == LMD_TYPE_STRING ? fn_to_cstr(source_format) : nullptr;
    if (source_format.item != ItemNull.item && (!syntax || (strcmp(syntax, "html") && strcmp(syntax, "xhtml"))))
        return radiant_string_item("render export: source_format must be html or xhtml");
    bool xhtml = syntax && !strcmp(syntax, "xhtml");
    Item transparent = radiant_obj_get(options.get(), "transparent");
    if (transparent.item != ItemNull.item && get_type_id(transparent) != LMD_TYPE_BOOL)
        return radiant_string_item("render export: transparent must be boolean");
    if (get_type_id(transparent) == LMD_TYPE_BOOL && it2b(transparent) && (output_kind != RENDER_OUTPUT_PNG || paged))
        return radiant_string_item("render export: transparent requires continuous PNG output");
    Item local = radiant_obj_get(options.get(), "local_resources");
    if (local.item != ItemNull.item && get_type_id(local) != LMD_TYPE_BOOL)
        return radiant_string_item("render export: local_resources must be boolean");
    base.set(radiant_obj_get(options.get(), "base_url"));
    if (base.get().item != ItemNull.item && get_type_id(base.get()) != LMD_TYPE_STRING)
        return radiant_string_item("render export: base_url must be a string");
    // Layout callbacks can allocate Lambda values; encoder strings need native ownership.
    lam::Temp<char> source(mem_strdup(fn_to_cstr(html.get()), MEM_CAT_RENDER));
    lam::Temp<char> filename(mem_strdup(fn_to_cstr(path.get()), MEM_CAT_RENDER));
    lam::Temp<char> base_url(base.get().item == ItemNull.item ? nullptr : mem_strdup(fn_to_cstr(base.get()), MEM_CAT_RENDER));
    if (!source || !filename || !filename.get()[0] || (base.get().item != ItemNull.item && !base_url))
        return radiant_string_item("render export: missing source/path or allocation failed");
    RenderOutputTarget target;
    render_output_target_init(&target, output_kind, filename.get());
    target.viewport_width = (int)width; // INT_CAST_OK: validated encoder viewport argument.
    target.viewport_height = (int)height; // INT_CAST_OK: validated encoder viewport argument.
    target.output_scale = (float)density;
    target.device_scale = (float)device_scale;
    target.jpeg_quality = (int)quality; // INT_CAST_OK: validated JPEG encoder quality.
    target.paged = paged;
    target.paged_options = lam::up(&paged_options);
    target.transparent_background = get_type_id(transparent) == LMD_TYPE_BOOL && it2b(transparent);
    int status = render_html_source_to_output_target(source.get(), &target, base_url.get(),
        get_type_id(local) == LMD_TYPE_BOOL && it2b(local), xhtml);
    return status == 0 ? radiant_bool_item(true) : radiant_string_item("render export: layout, resource, encoding, or destination write failed");
}

// Batch intrinsic measurements use the same CSS/font/fallback path as rendering.
RADIANT_C_API Item fn_radiant_measure_html(Item html_item, Item width_item, Item height_item) {
    if (get_type_id(html_item) != LMD_TYPE_STRING) return ItemNull;
    RootFrame source_roots(1);
    Rooted<Item> source(source_roots, html_item);
    // retain source bytes across user layout callbacks, independently of the GC heap.
    lam::Temp<char> html_source(mem_strdup(fn_to_cstr(source.get()), MEM_CAT_RENDER));
    if (!html_source) return ItemNull;
    int viewport_width = 0;
    int viewport_height = 0;
    if (!radiant_item_to_int(width_item, &viewport_width) ||
        !radiant_item_to_int(height_item, &viewport_height) ||
        viewport_width <= 0 || viewport_height <= 0) {
        log_error("JUBE_RADIANT_MEASURE_HTML: expected positive viewport dimensions");
        return ItemNull;
    }
    DomDocument* doc = radiant_load_html_source(html_source.get(),
        viewport_width, viewport_height, "MEASURE_HTML");
    if (!doc) return ItemNull;
    RadiantLayoutResource* resource = radiant_layout_resource_for_document(doc, "MEASURE_HTML");
    if (!resource || !radiant_layout_document(doc, &resource->ui_context,
        viewport_width, viewport_height, "MEASURE_HTML")) {
        free_document(doc);
        return ItemNull;
    }

    DomElement* body = dom_document_body_element(doc);
    int count = 0;
    for (DomElement* child = body ? body->first_child_element() : nullptr;
         child; child = child->next_sibling_element()) count++;
    RootFrame roots(2);
    Rooted<Item> result(roots, radiant_array_new_item(count));
    Rooted<Item> box(roots, ItemNull);
    for (DomElement* child = body ? body->first_child_element() : nullptr;
         child; child = child->next_sibling_element()) {
        if (child->view_type == RDT_VIEW_NONE) {
            radiant_array_push_item(result.get(), ItemNull);
            continue;
        }
        box.set(radiant_obj_new());
        radiant_rooted_obj_set(box, "width", radiant_float_item(child->width));
        radiant_rooted_obj_set(box, "height", radiant_float_item(child->height));
        float baseline = child->blk ? child->block()->first_line_baseline : child->height;
        radiant_rooted_obj_set(box, "baseline", radiant_float_item(baseline));
        radiant_array_push_item(result.get(), box.get());
    }
    // Only copied scalar metrics escape; the document owns all layout/font resources.
    free_document(doc);
    return result.get();
}

// stateful UAX #29 boundaries keep combining marks, emoji sequences, and flag pairs intact.
RADIANT_C_API Item fn_radiant_graphemes(Item text_item) {
    if (get_type_id(text_item) != LMD_TYPE_STRING || text_item.get_string()->len > INT_MAX) return ItemNull;
    RootFrame roots(2);
    Rooted<Item> source(roots, text_item);
    const size_t length = source.get().get_string()->len;
    Rooted<Item> result(roots, radiant_array_new_item((int)length));
    size_t start = 0, offset = 0;
    utf8proc_int32_t previous = 0, state = 0;
    while (offset < length) {
        utf8proc_int32_t current = 0;
        utf8proc_ssize_t bytes = utf8proc_iterate(
            (const utf8proc_uint8_t*)source.get().get_string()->chars + offset,
            (utf8proc_ssize_t)(length - offset), &current);
        if (bytes <= 0) return ItemNull;
        if (offset && utf8proc_grapheme_break_stateful(previous, current, &state)) {
            Item cluster = radiant_string_item_n(source.get().get_string()->chars + start, offset - start);
            radiant_array_push_item(result.get(), cluster);
            start = offset;
        }
        previous = current;
        offset += (size_t)bytes;
    }
    if (start < length) {
        Item cluster = radiant_string_item_n(source.get().get_string()->chars + start, length - start);
        radiant_array_push_item(result.get(), cluster);
    }
    return result.get();
}

static bool radiant_font_style(Item item, FontStyleDesc* style, char (&family_buffer)[256]) {
    if (get_type_id(item) != LMD_TYPE_MAP && get_type_id(item) != LMD_TYPE_VMAP) return false;
    RootFrame roots(1);
    Rooted<Item> owner(roots, item);
    *style = {};
    style->family = "sans-serif";
    style->size_px = 16.0f;
    style->weight = FONT_WEIGHT_NORMAL;
    Item family = radiant_obj_get(owner.get(), "font_family");
    if (!radiant_item_is_missing(family)) {
        if (get_type_id(family) != LMD_TYPE_STRING || !family.get_string()->len ||
            family.get_string()->len >= sizeof(family_buffer) ||
            strlen(family.get_string()->chars) != family.get_string()->len) return false;
        // virtual maps may materialize transient strings; native descriptors own a copy.
        str_copy(family_buffer, sizeof(family_buffer), family.get_string()->chars, family.get_string()->len);
        style->family = family_buffer;
    }
    Item size = radiant_obj_get(owner.get(), "font_size");
    if (!radiant_item_is_missing(size) && (!radiant_item_to_float(size, &style->size_px) ||
        !isfinite(style->size_px) || style->size_px <= 0.0f)) return false;
    Item weight = radiant_obj_get(owner.get(), "font_weight");
    float weight_value = 400.0f;
    if (get_type_id(weight) == LMD_TYPE_STRING) {
        const char* name = weight.get_string()->chars;
        if (strcmp(name, "normal") == 0) weight_value = 400.0f;
        else if (strcmp(name, "bold") == 0) weight_value = 700.0f;
        else return false;
        weight = ItemNull;
    }
    if (!radiant_item_is_missing(weight) && (!radiant_item_to_float(weight, &weight_value) ||
        !isfinite(weight_value) || weight_value < 1.0f || weight_value > 1000.0f ||
        floorf(weight_value) != weight_value)) return false;
    style->weight = (FontWeight)(int)weight_value;
    Item slant = radiant_obj_get(owner.get(), "font_style");
    if (!radiant_item_is_missing(slant)) {
        if (get_type_id(slant) != LMD_TYPE_STRING) return false;
        const char* name = slant.get_string()->chars;
        if (strcmp(name, "italic") == 0) style->slant = FONT_SLANT_ITALIC;
        else if (strcmp(name, "oblique") == 0) style->slant = FONT_SLANT_OBLIQUE;
        else if (strcmp(name, "normal") != 0) return false;
    }
    return true;
}

struct RadiantQueryFace {
    FontStyleDesc style;
    char family[256];
    const uint8_t* data;
    size_t length;
};

static bool radiant_query_face(Item faces, int64_t index, RadiantQueryFace* face) {
    RootFrame roots(1);
    Rooted<Item> owner(roots, item_at(faces, index));
    if (!radiant_font_style(owner.get(), &face->style, face->family)) return false;
    Item bytes = radiant_obj_get(owner.get(), "data");
    if (get_type_id(bytes) != LMD_TYPE_BINARY || !bytes.get_binary()->len) return false;
    face->data = binary_data(bytes.get_binary());
    face->length = bytes.get_binary()->len;
    return true;
}

// font snapshots are supplied by lambda-io; these queries never acquire resources.
// Query font contexts built so far. Each one scans the font directories, so a
// repeated query must reuse its cached context (radiant_query_font_key).
static uint64_t g_radiant_query_font_builds = 0;

RADIANT_C_API uint64_t radiant_query_font_build_count(void) {
    return __atomic_load_n(&g_radiant_query_font_builds, __ATOMIC_RELAXED);
}

static FontContext* radiant_build_query_fonts(Item faces) {
    if (!radiant_item_is_missing(faces) && !is_array_family_type_id(get_type_id(faces))) return nullptr;
    RootFrame owner_roots(1);
    Rooted<Item> owner(owner_roots, faces);
    FontContextConfig config = {};
    config.pixel_ratio = 1.0f;
    FontContext* fonts = font_context_create(&config);
    if (!fonts) return nullptr;
    __atomic_add_fetch(&g_radiant_query_font_builds, 1, __ATOMIC_RELAXED);
    int64_t count = radiant_item_is_missing(faces) ? 0 : fn_len(faces);
    for (int64_t index = 0; index < count; index++) {
        RadiantQueryFace face = {};
        if (!radiant_query_face(owner.get(), index, &face)) { font_context_destroy(fonts); return nullptr; }
        FontFaceSource source = {};
        source.data = face.data;
        source.data_length = face.length;
        FontFaceDesc descriptor = {};
        descriptor.family = face.style.family; descriptor.weight = face.style.weight; descriptor.slant = face.style.slant;
        descriptor.sources = &source; descriptor.source_count = 1;
        if (!font_face_register(fonts, &descriptor)) { font_context_destroy(fonts); return nullptr; }
        // reject a corrupt explicit resource before system fallback can hide it.
        FontHandle* handle = font_face_load(fonts, &descriptor, face.style.size_px);
        if (!handle) { font_context_destroy(fonts); return nullptr; }
        font_handle_release(handle);
    }
    return fonts;
}

struct RadiantQueryFontCache {
    FontContext* fonts;
    ByteBuilder key;
    LruCache* math_glyphs;
};

static void radiant_query_math_cache_clear(void* opaque) {
    RadiantQueryFontCache* cache = (RadiantQueryFontCache*)opaque;
    if (cache->math_glyphs) lru_cache_free(cache->math_glyphs);
    cache->math_glyphs = nullptr;
}

static void radiant_query_font_cache_clear(void* opaque) {
    RadiantQueryFontCache* cache = (RadiantQueryFontCache*)opaque;
    radiant_query_math_cache_clear(cache);
    if (cache->fonts) font_context_destroy(cache->fonts);
    cache->fonts = nullptr;
    byte_builder_destroy(&cache->key);
}

static void radiant_query_font_cache_destroy(void* opaque) {
    radiant_query_font_cache_clear(opaque);
    mem_free(opaque);
}

static const uint32_t RADIANT_QUERY_FONT_CACHE_OWNER = 0x52464e54; // RFNT
static const ContextCapsuleOps radiant_query_font_cache_ops = {
    "radiant.query_fonts", CONTEXT_CAPSULE_LIFETIME_REALM, sizeof(RadiantQueryFontCache),
    nullptr, radiant_query_math_cache_clear, radiant_query_font_cache_destroy
};

struct RadiantQueryFontKey {
    ByteBuilder* write;
    const ByteBuilder* match;
    size_t offset = 0;

    bool field(const void* bytes, size_t size) {
        constexpr size_t limit = 8 * 1024 * 1024;
        if (write) return byte_builder_append_limited(write, bytes, size, limit);
        if (size > match->length - offset || memcmp(match->data + offset, bytes, size) != 0)
            return false;
        offset += size;
        return true;
    }
};

// Compare exact bytes and normalized styles in place on a hit. Rebuilding a
// second copy of the font snapshot for every glyph query wastes memory bandwidth.
static bool radiant_query_font_key(Item faces, RadiantQueryFontKey key) {
    // a query without faces (system fonts only) is the common case and needs a
    // key too: rebuilding its context per call rescanned every font directory.
    // Accept exactly what radiant_build_query_fonts accepts.
    if (!radiant_item_is_missing(faces) && !is_array_family_type_id(get_type_id(faces))) return false;
    RootFrame roots(1);
    Rooted<Item> owner(roots, faces);
    int64_t count = radiant_item_is_missing(faces) ? 0 : fn_len(owner.get());
    if (count < 0) return false;
    if (!key.field(&count, sizeof(count))) return false;
    for (int64_t index = 0; index < count; index++) {
        RadiantQueryFace face = {};
        if (!radiant_query_face(owner.get(), index, &face)) return false;
        if (!key.field(face.style.family, strlen(face.style.family) + 1) ||
            !key.field(&face.style.size_px, sizeof(face.style.size_px)) ||
            !key.field(&face.style.weight, sizeof(face.style.weight)) ||
            !key.field(&face.style.slant, sizeof(face.style.slant)) ||
            !key.field(&face.length, sizeof(face.length)) ||
            !key.field(face.data, face.length)) return false;
    }
    return !key.match || key.offset == key.match->length;
}

struct RadiantQueryFonts {
    FontContext* fonts;
    bool owned;

    explicit RadiantQueryFonts(Item faces) : fonts(nullptr), owned(true) {
        RootFrame roots(1);
        Rooted<Item> owner(roots, faces);
        RadiantQueryFontCache* cache = ::context
            ? (RadiantQueryFontCache*)context_capsule_extension(::context, RADIANT_QUERY_FONT_CACHE_OWNER, 0)
            : nullptr;
        if (cache && cache->fonts && radiant_query_font_key(owner.get(), {nullptr, &cache->key})) {
            fonts = cache->fonts;
            owned = false;
            return;
        }
        ByteBuilder key = {};
        if (::context && byte_builder_init(&key, 1024, MEM_CAT_RENDER, false) &&
                radiant_query_font_key(owner.get(), {&key, nullptr})) {
            fonts = radiant_build_query_fonts(owner.get());
            if (fonts && !cache) {
                cache = (RadiantQueryFontCache*)mem_calloc(1, sizeof(*cache), MEM_CAT_RENDER);
                if (cache && !context_capsule_extension_install(::context,
                        RADIANT_QUERY_FONT_CACHE_OWNER, 0, cache, &radiant_query_font_cache_ops)) {
                    mem_free(cache);
                    cache = nullptr;
                }
            }
            if (fonts && cache) {
                // publish only a validated snapshot; invalid replacements cannot
                // poison the previous entry. Native storage owns every font byte.
                radiant_query_font_cache_clear(cache);
                cache->fonts = fonts;
                cache->key = key;
                key = {};
                owned = false;
            }
        } else fonts = radiant_build_query_fonts(owner.get());
        byte_builder_destroy(&key);
    }

    ~RadiantQueryFonts() { if (owned && fonts) font_context_destroy(fonts); }
    RadiantQueryFonts(const RadiantQueryFonts&) = delete;
    RadiantQueryFonts& operator=(const RadiantQueryFonts&) = delete;
};

static Item radiant_text_bounds(const Bound* bounds) {
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_obj_new());
    radiant_rooted_obj_set(result, "left", radiant_float_item(bounds->left));
    radiant_rooted_obj_set(result, "top", radiant_float_item(bounds->top));
    radiant_rooted_obj_set(result, "right", radiant_float_item(bounds->right));
    radiant_rooted_obj_set(result, "bottom", radiant_float_item(bounds->bottom));
    return result.get();
}

static Item radiant_text_measurement(const SvgTextMeasurement* metric, bool detailed) {
    Bound bounds = metric->logical;
    if (metric->has_ink) {
        bounds.left = fminf(bounds.left, metric->ink.left); bounds.top = fminf(bounds.top, metric->ink.top);
        bounds.right = fmaxf(bounds.right, metric->ink.right); bounds.bottom = fmaxf(bounds.bottom, metric->ink.bottom);
    }
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_text_bounds(&bounds));
    radiant_rooted_obj_set(result, "width", radiant_float_item(metric->advance));
    radiant_rooted_obj_set(result, "height", radiant_float_item(bounds.bottom - bounds.top));
    radiant_rooted_obj_set(result, "baseline", radiant_float_item(-bounds.top));
    if (detailed) {
        radiant_rooted_obj_set(result, "advance", radiant_float_item(metric->advance));
        radiant_rooted_obj_set(result, "logical", radiant_text_bounds(&metric->logical));
        radiant_rooted_obj_set(result, "ink", metric->has_ink ? radiant_text_bounds(&metric->ink) : ItemNull);
    }
    return result.get();
}

struct RadiantMeasuredFonts {
    ArrayList** requests;
    bool valid;
};

static void radiant_record_measured_font(void* context, size_t request, FontHandle* font) {
    RadiantMeasuredFonts* result = (RadiantMeasuredFonts*)context;
    if (!result->valid) return;
    const char* family = nullptr;
    if (!font_handle_get_style(font, &family, nullptr, nullptr, nullptr) || !family) {
        result->valid = false;
        return;
    }
    ArrayList* names = result->requests[request];
    if (!names) result->requests[request] = names = arraylist_new(2);
    if (!names) { result->valid = false; return; }
    for (int index = 0; index < names->length; index++) {
        if (strcmp((const char*)names->data[index], family) == 0) return;
    }
    // copy before the borrowed fallback handle is released by the shared measurer.
    char* copy = mem_strdup(family, MEM_CAT_RENDER);
    if (!copy) { result->valid = false; return; }
    if (!arraylist_append(names, copy)) { mem_free(copy); result->valid = false; }
}

RADIANT_C_API Item fn_radiant_measure_text(Item requests_item, Item faces_item) {
    if (!is_array_family_type_id(get_type_id(requests_item))) return ItemNull;
    RootFrame roots(5);
    Rooted<Item> source(roots, requests_item), faces(roots, faces_item), result(roots, ItemNull), box(roots, ItemNull),
        names(roots, ItemNull);
    int64_t length = fn_len(source.get());
    if (length < 0 || length > INT_MAX) return ItemNull;
    int count = (int)length;
    if (!count) return radiant_array_new_item(0);
    TextMeasureRequest* requests = (TextMeasureRequest*)mem_calloc(count, sizeof(TextMeasureRequest), MEM_CAT_RENDER);
    SvgTextMeasurement* metrics = (SvgTextMeasurement*)mem_calloc(count, sizeof(SvgTextMeasurement), MEM_CAT_RENDER);
    RadiantMeasuredFonts resolved = {(ArrayList**)mem_calloc(count, sizeof(ArrayList*), MEM_CAT_RENDER), true};
    RadiantQueryFonts font_query(requests && metrics && resolved.requests ? faces.get() : ItemNull);
    FontContext* fonts = requests && metrics && resolved.requests ? font_query.fonts : nullptr;
    bool valid = fonts != nullptr;
    for (int index = 0; valid && index < count; index++) {
        RootFrame request_roots(3);
        Rooted<Item> request(request_roots, item_at(source.get(), index)), text(request_roots, ItemNull), style(request_roots, ItemNull);
        if (get_type_id(request.get()) != LMD_TYPE_MAP && get_type_id(request.get()) != LMD_TYPE_VMAP) { valid = false; break; }
        text.set(radiant_obj_get(request.get(), "text"));
        style.set(radiant_obj_get(request.get(), "font"));
        valid = get_type_id(text.get()) == LMD_TYPE_STRING &&
            radiant_font_style(style.get(), &requests[index].font, requests[index].font_family);
        if (!valid) {
            log_debug("RADIANT_TEXT_QUERY invalid request index=%d text_type=%d", index, get_type_id(text.get()));
            break;
        }
        requests[index].length = text.get().get_string()->len;
        requests[index].text = mem_dup_n(text.get().get_string()->chars, requests[index].length, MEM_CAT_RENDER);
        if (!requests[index].text) { valid = false; break; }
        if (!str_utf8_valid(requests[index].text, requests[index].length)) { valid = false; break; }
        const char* keys[] = {"letter_spacing", "word_spacing"};
        float* values[] = {&requests[index].letter_spacing, &requests[index].word_spacing};
        for (int field = 0; valid && field < 2; field++) {
            Item value = radiant_obj_get(style.get(), keys[field]);
            if (!radiant_item_is_missing(value)) valid = radiant_item_to_float(value, values[field]) && isfinite(*values[field]);
        }
    }
    bool measured = valid && text_measure_batch(fonts, requests, metrics, count, radiant_record_measured_font, &resolved) && resolved.valid;
    if (!measured) log_debug("RADIANT_TEXT_QUERY failed validation=%d count=%d", valid, count);
    if (measured) {
        result.set(radiant_array_new_item(count));
        for (int index = 0; index < count; index++) {
            box.set(radiant_text_measurement(&metrics[index], true));
            ArrayList* families = resolved.requests[index];
            names.set(radiant_array_new_item(families ? families->length : 0));
            for (int family = 0; families && family < families->length; family++) {
                Item name = radiant_string_item((const char*)families->data[family]);
                radiant_array_push_item(names.get(), name);
            }
            radiant_rooted_obj_set(box, "resolved_fonts", names.get());
            radiant_array_push_item(result.get(), box.get());
        }
    }
    if (requests) {
        for (int index = 0; index < count; index++) if (requests[index].text) mem_free((void*)requests[index].text);
        mem_free(requests);
    }
    if (metrics) mem_free(metrics);
    if (resolved.requests) {
        for (int index = 0; index < count; index++) {
            ArrayList* families = resolved.requests[index];
            if (!families) continue;
            for (int family = 0; family < families->length; family++) mem_free(families->data[family]);
            arraylist_free(families);
        }
        mem_free(resolved.requests);
    }
    return result.get();
}

static Item radiant_math_glyph_geometry(FontHandle* font, uint16_t glyph, const FontMathGlyph* info, float scale) {
    float advance = font_get_glyph_advance_by_index(font, glyph);
    if (advance < 0.0f) return ItemNull;
    Arena* arena = mem_arena_create(nullptr, MEM_ROLE_RENDER, "math.glyph_geometry");
    RdtPath* path = rdt_path_new();
    StrBuf* svg = strbuf_new();
    bool valid = arena && path && svg &&
        render_path_append_font_glyph_index(path, font, glyph, 0.0f, 0.0f, 1.0f, arena) &&
        render_path_append_svg(svg, path);
    RootFrame roots(1);
    Rooted<Item> result(roots, ItemNull);
    if (valid) {
        Bound bounds = {};
        bool ink = rdt_path_get_bounds(path, &bounds.left, &bounds.top, &bounds.right, &bounds.bottom);
        result.set(radiant_obj_new());
        radiant_rooted_obj_set(result, "glyph", radiant_int_item(glyph));
        const char* family = nullptr;
        float size = 0.0f;
        FontWeight weight = FONT_WEIGHT_NORMAL;
        FontSlant slant = FONT_SLANT_NORMAL;
        font_handle_get_style(font, &family, &size, &weight, &slant);
        // text painting must retain the resolved face, including style fallback.
        radiant_rooted_obj_set(result, "font_family", radiant_string_item(family));
        radiant_rooted_obj_set(result, "font_size", radiant_float_item(size));
        radiant_rooted_obj_set(result, "font_weight", radiant_int_item(weight));
        radiant_rooted_obj_set(result, "font_style", radiant_string_item(slant == FONT_SLANT_ITALIC ? "italic" :
            slant == FONT_SLANT_OBLIQUE ? "oblique" : "normal"));
        radiant_rooted_obj_set(result, "advance", radiant_float_item(advance));
        radiant_rooted_obj_set(result, "ink", ink ? radiant_text_bounds(&bounds) : ItemNull);
        radiant_rooted_obj_set(result, "path", radiant_string_item(svg->str));
        radiant_rooted_obj_set(result, "italic", radiant_float_item(info->italic * scale));
        radiant_rooted_obj_set(result, "accent", info->has_accent ? radiant_float_item(info->accent * scale) : ItemNull);
    }
    if (svg) strbuf_free(svg);
    if (path) rdt_path_free(path);
    if (arena) mem_arena_destroy(arena);
    return result.get();
}

static Item radiant_math_construction(FontHandle* font, const FontMathTable* math,
    uint16_t glyph, bool vertical, float scale) {
    FontMathConstruction construction = {};
    if (math && !font_math_construction(math, glyph, vertical, &construction)) return ItemNull;
    RootFrame roots(4);
    Rooted<Item> result(roots, radiant_obj_new()), variants(roots, radiant_array_new_item(construction.variant_count)),
        parts(roots, radiant_array_new_item(construction.part_count)), entry(roots, ItemNull);
    for (uint16_t index = 0; index < construction.variant_count; index++) {
        FontMathVariant variant;
        if (!font_math_variant(&construction, index, &variant)) return ItemNull;
        FontMathGlyph info;
        if (!font_math_glyph(math, variant.glyph, &info)) return ItemNull;
        entry.set(radiant_math_glyph_geometry(font, variant.glyph, &info, scale));
        if (radiant_item_is_missing(entry.get())) return ItemNull;
        radiant_rooted_obj_set(entry, "extent", radiant_float_item(variant.advance * scale));
        radiant_array_push_item(variants.get(), entry.get());
    }
    for (uint16_t index = 0; index < construction.part_count; index++) {
        FontMathPart part;
        if (!font_math_part(&construction, index, &part)) return ItemNull;
        FontMathGlyph info;
        if (!font_math_glyph(math, part.glyph, &info)) return ItemNull;
        entry.set(radiant_math_glyph_geometry(font, part.glyph, &info, scale));
        if (radiant_item_is_missing(entry.get())) return ItemNull;
        radiant_rooted_obj_set(entry, "start_connector", radiant_float_item(part.start_connector * scale));
        radiant_rooted_obj_set(entry, "end_connector", radiant_float_item(part.end_connector * scale));
        radiant_rooted_obj_set(entry, "extent", radiant_float_item(part.advance * scale));
        radiant_rooted_obj_set(entry, "extender", radiant_bool_item(part.extender));
        radiant_array_push_item(parts.get(), entry.get());
    }
    radiant_rooted_obj_set(result, "variants", variants.get());
    radiant_rooted_obj_set(result, "parts", parts.get());
    radiant_rooted_obj_set(result, "min_overlap", radiant_float_item(construction.min_overlap * scale));
    radiant_rooted_obj_set(result, "italic", radiant_float_item(construction.italic * scale));
    return result.get();
}

static Item radiant_math_glyph_record(FontHandle* font, const FontMathTable* math,
    uint32_t codepoint, float scale) {
    uint32_t glyph = font_get_glyph_index(font, codepoint);
    // math corrections and variants must belong to this face, never a silent fallback.
    if (!glyph || glyph > UINT16_MAX) return ItemNull;
    FontMathGlyph info = {};
    if (math && !font_math_glyph(math, (uint16_t)glyph, &info)) return ItemNull;
    RootFrame roots(6);
    Rooted<Item> result(roots, radiant_math_glyph_geometry(font, (uint16_t)glyph, &info, scale)),
        kerns(roots, radiant_obj_new()), entries(roots, ItemNull), entry(roots, ItemNull),
        vertical(roots, ItemNull), horizontal(roots, ItemNull);
    if (radiant_item_is_missing(result.get())) return ItemNull;
    radiant_rooted_obj_set(result, "codepoint", radiant_int_item(codepoint));
    radiant_rooted_obj_set(result, "extended", radiant_bool_item(info.extended));
    radiant_rooted_obj_set(result, "has_math", radiant_bool_item(math != nullptr));
    const char* corners[] = {"top_right", "top_left", "bottom_right", "bottom_left"};
    for (unsigned corner = 0; corner < 4; corner++) {
        const FontMathTable* kern = &info.kern[corner];
        unsigned heights = kern->data ? read_be16(kern->data) : 0;
        unsigned count = kern->data ? heights + 1 : 0;
        entries.set(radiant_array_new_item((int)count));
        for (unsigned index = 0; index < count; index++) {
            int16_t height, value;
            if (!font_math_kern_entry(kern, (uint16_t)index, &height, &value)) return ItemNull;
            entry.set(radiant_obj_new());
            radiant_rooted_obj_set(entry, "height", index < heights ? radiant_float_item(height * scale) : ItemNull);
            radiant_rooted_obj_set(entry, "kern", radiant_float_item(value * scale));
            radiant_array_push_item(entries.get(), entry.get());
        }
        radiant_rooted_obj_set(kerns, corners[corner], entries.get());
    }
    radiant_rooted_obj_set(result, "kerns", kerns.get());
    vertical.set(radiant_math_construction(font, math, (uint16_t)glyph, true, scale));
    horizontal.set(radiant_math_construction(font, math, (uint16_t)glyph, false, scale));
    if (radiant_item_is_missing(vertical.get()) || radiant_item_is_missing(horizontal.get())) return ItemNull;
    radiant_rooted_obj_set(result, "vertical", vertical.get());
    radiant_rooted_obj_set(result, "horizontal", horizontal.get());
    return result.get();
}

struct RadiantMathGlyphCacheEntry {
    Context* owner;
    FontHandle* font;
    uint64_t value;
};

static void radiant_math_glyph_cache_evict(const char*, void* opaque, size_t, void*) {
    RadiantMathGlyphCacheEntry* entry = (RadiantMathGlyphCacheEntry*)opaque;
    heap_unregister_gc_root_for(entry->owner, &entry->value);
    font_handle_release(entry->font);
    mem_free(entry);
}

static Item radiant_math_cached_glyph_record(FontContext* fonts, FontHandle* font,
        const FontMathTable* math, uint32_t codepoint, float scale) {
    RadiantQueryFontCache* cache = ::context ? (RadiantQueryFontCache*)context_capsule_extension(
        ::context, RADIANT_QUERY_FONT_CACHE_OWNER, 0) : nullptr;
    if (!cache || cache->fonts != fonts)
        return radiant_math_glyph_record(font, math, codepoint, scale);
    if (!cache->math_glyphs) {
        LruCacheConfig config = {};
        config.max_entries = 2048;
        config.on_evict = radiant_math_glyph_cache_evict;
        cache->math_glyphs = lru_cache_new(&config);
    }
    // retain the actual resolved face, not its requested family; fallback and
    // font-resource replacement must never alias another face's geometry.
    uint32_t scale_bits;
    memcpy(&scale_bits, &scale, sizeof(scale_bits));
    char key[80];
    snprintf(key, sizeof(key), "%p:%x:%x", (void*)font, codepoint, scale_bits);
    RadiantMathGlyphCacheEntry* entry = cache->math_glyphs
        ? (RadiantMathGlyphCacheEntry*)lru_cache_get(cache->math_glyphs, key) : nullptr;
    if (entry) return (Item){.item = entry->value};
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_math_glyph_record(font, math, codepoint, scale));
    if (!cache->math_glyphs || radiant_item_is_missing(result.get())) return result.get();
    entry = (RadiantMathGlyphCacheEntry*)mem_calloc(1, sizeof(*entry), MEM_CAT_RENDER);
    if (!entry) return result.get();
    entry->owner = ::context;
    entry->value = result.get().item;
    if (!heap_register_gc_root_for(entry->owner, &entry->value)) {
        mem_free(entry);
        return result.get();
    }
    entry->font = font_handle_retain(font);
    // the cache is a second immutable observer; writes through a returned
    // record must detach. Realm release unregisters every precise root.
    cow_mark_shared(result.get());
    if (!lru_cache_put(cache->math_glyphs, key, entry, sizeof(*entry)))
        radiant_math_glyph_cache_evict(key, entry, sizeof(*entry), nullptr);
    return result.get();
}

static Item radiant_font_metrics_record(FontHandle* handle, const FontMetrics* metrics, float size) {
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_obj_new());
    const char* names[] = {"ascent", "descent", "line_gap", "line_height", "x_height", "cap_height", "space_width", "units_per_em",
        "underline_thickness", "subscript_y_offset", "superscript_y_offset"};
    float values[] = {metrics->ascender, -metrics->descender, metrics->line_gap, metrics->line_height,
        metrics->x_height, metrics->cap_height, metrics->space_width, metrics->em_size,
        metrics->underline_thickness, metrics->subscript_y_offset, metrics->superscript_y_offset};
    for (size_t index = 0; index < sizeof(values) / sizeof(values[0]); index++)
        radiant_rooted_obj_set(result, names[index], radiant_float_item(values[index]));
    const char* family = nullptr;
    font_handle_get_style(handle, &family, nullptr, nullptr, nullptr);
    radiant_rooted_obj_set(result, "font_family", radiant_string_item(family));
    radiant_rooted_obj_set(result, "font_size", radiant_float_item(size));
    return result.get();
}

// D9.1.2: scripts acquire bytes and choose layout; the host returns image facts.
RADIANT_C_API Item fn_radiant_image_metrics(Item data_item) {
    if (get_type_id(data_item) != LMD_TYPE_BINARY) return ItemNull;
    Binary* data = data_item.get_binary();
    int width = 0, height = 0;
    if (!image_get_dimensions_from_memory(binary_data(data), data->len, &width, &height) ||
        width <= 0 || height <= 0) return ItemNull;
    const char* mime = image_mime_type_from_memory(binary_data(data), data->len);
    RootFrame roots(1);
    Rooted<Item> result(roots, radiant_obj_new());
    radiant_rooted_obj_set(result, "width", radiant_int_item(width));
    radiant_rooted_obj_set(result, "height", radiant_int_item(height));
    radiant_rooted_obj_set(result, "mime_type", radiant_string_item(mime));
    return result.get();
}

RADIANT_C_API Item fn_radiant_math_metrics(Item style_item, Item codepoints_item, Item faces_item) {
    RootFrame roots(7);
    Rooted<Item> style_root(roots, style_item), source(roots, codepoints_item), faces(roots, faces_item),
        result(roots, ItemNull), constants(roots, ItemNull), glyphs(roots, ItemNull), glyph(roots, ItemNull);
    FontStyleDesc style;
    char family_buffer[256];
    if (!is_array_family_type_id(get_type_id(source.get())) || !radiant_font_style(style_root.get(), &style, family_buffer)) return ItemNull;
    int64_t count = fn_len(source.get());
    if (count < 0 || count > INT_MAX) return ItemNull;
    Item fallback_item = radiant_obj_get(style_root.get(), "fallback");
    bool allow_fallback = get_type_id(fallback_item) == LMD_TYPE_BOOL && fallback_item.bool_val;
    RadiantQueryFonts font_query(faces.get());
    FontContext* fonts = font_query.fonts;
    FontHandle* handle = fonts ? font_resolve(fonts, &style) : nullptr;
    const FontMetrics* metrics = handle ? font_get_metrics(handle) : nullptr;
    FontMathTable math = {};
    bool has_math = handle && font_get_math_table(handle, &math);
    // missing MATH is a normal capability result; a present but corrupt table is an error.
    bool valid = metrics && metrics->em_size > 0.0f && (has_math || !math.data);
    if (valid) {
        float scale = style.size_px / metrics->em_size;
        if (has_math) constants.set(radiant_obj_new());
        for (int index = 0; has_math && valid && index < FONT_MATH_CONSTANT_COUNT; index++) {
            FontMathConstant constant = (FontMathConstant)index;
            int32_t value;
            valid = font_math_constant(&math, constant, &value);
            if (valid) radiant_rooted_obj_set(constants, font_math_constant_name(constant),
                radiant_float_item(font_math_constant_is_percent(constant) ? value : value * scale));
        }
        glyphs.set(radiant_array_new_item((int)count));
        for (int64_t index = 0; valid && index < count; index++) {
            Item codepoint = item_at(source.get(), index);
            int cp;
            valid = radiant_item_to_index(codepoint, &cp) && cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff);
            if (valid) {
                FontHandle* fallback = allow_fallback && !font_has_codepoint(handle, (uint32_t)cp)
                    ? font_resolve_for_codepoint(fonts, &style, (uint32_t)cp) : nullptr;
                if (fallback) {
                    // Fallback glyph corrections, metrics and paint must all come from its actual face.
                    FontMathTable fallback_math = {};
                    bool fallback_has_math = font_get_math_table(fallback, &fallback_math);
                    const FontMetrics* fallback_metrics = font_get_metrics(fallback);
                    glyph.set(fallback_metrics && fallback_metrics->em_size > 0.0f && (fallback_has_math || !fallback_math.data)
                        ? radiant_math_cached_glyph_record(fonts, fallback, fallback_has_math ? &fallback_math : nullptr,
                            (uint32_t)cp, style.size_px / fallback_metrics->em_size) : ItemNull);
                    font_handle_release(fallback);
                } else glyph.set(radiant_math_cached_glyph_record(fonts, handle, has_math ? &math : nullptr, (uint32_t)cp, scale));
                radiant_array_push_item(glyphs.get(), glyph.get());
            }
        }
        if (valid) {
            result.set(radiant_obj_new());
            radiant_rooted_obj_set(result, "has_math", radiant_bool_item(has_math));
            radiant_rooted_obj_set(result, "font_metrics", radiant_font_metrics_record(handle, metrics, style.size_px));
            radiant_rooted_obj_set(result, "constants", constants.get());
            radiant_rooted_obj_set(result, "glyphs", glyphs.get());
            radiant_rooted_obj_set(result, "font_size", radiant_float_item(style.size_px));
            radiant_rooted_obj_set(result, "units_per_em", radiant_float_item(metrics->em_size));
            const char* family = nullptr;
            font_handle_get_style(handle, &family, nullptr, nullptr, nullptr);
            radiant_rooted_obj_set(result, "font_family", radiant_string_item(family ? family : style.family));
        }
    }
    if (handle) font_handle_release(handle);
    return result.get();
}

RADIANT_C_API Item fn_radiant_font_metrics(Item style_item, Item faces_item) {
    RootFrame roots(3);
    Rooted<Item> style_root(roots, style_item), faces(roots, faces_item), result(roots, ItemNull);
    FontStyleDesc style;
    char family_buffer[256];
    if (!radiant_font_style(style_root.get(), &style, family_buffer)) return ItemNull;
    RadiantQueryFonts font_query(faces.get());
    FontContext* fonts = font_query.fonts;
    FontHandle* handle = fonts ? font_resolve(fonts, &style) : nullptr;
    const FontMetrics* metrics = handle ? font_get_metrics(handle) : nullptr;
    if (metrics) result.set(radiant_font_metrics_record(handle, metrics, style.size_px));
    if (handle) font_handle_release(handle);
    return result.get();
}

// SVG measurements share the painter's layout and return only copied scalar facts (D5.2.2).
RADIANT_C_API Item fn_radiant_measure_svg_text(Item html_item, Item width_item, Item height_item) {
    int width = 0, height = 0;
    if (get_type_id(html_item) != LMD_TYPE_STRING ||
        !radiant_item_to_int(width_item, &width) || !radiant_item_to_int(height_item, &height) ||
        width <= 0 || height <= 0) return ItemNull;
    DomDocument* doc = radiant_load_html_source(fn_to_cstr(html_item), width, height, "MEASURE_SVG_TEXT");
    if (!doc) return ItemNull;
    DomElement* body = dom_document_body_element(doc);
    DomElement* svg = nullptr;
    // HTML sources can contain text siblings; element casts do not filter them.
    for (DomNode* node = body ? body->first_child : nullptr; node; node = node->next_sibling) {
        if (!node->is_element()) continue;
        DomElement* element = node->as_element();
        if (element->tag_name() && strcmp(element->tag_name(), "svg") == 0) { svg = element; break; }
    }
    if (!svg) {
        free_document(doc);
        return ItemNull;
    }
    size_t count = 0;
    for (DomNode* node = svg->first_child; node; node = node->next_sibling) {
        if (!node->is_element()) continue;
        DomElement* text = node->as_element();
        if (text->tag_name() && strcmp(text->tag_name(), "text") == 0) count++;
    }
    SvgTextMeasurement* metrics = count ? (SvgTextMeasurement*)mem_calloc(count, sizeof(SvgTextMeasurement),
        MEM_CAT_RENDER) : nullptr;
    SvgLengthContext lengths = {};
    lengths.viewport_width = (float)width; lengths.viewport_height = (float)height;
    lengths.font_size = 16.0f;
    if ((count && !metrics) || !svg_text_measure_batch(svg, &lengths, metrics, count)) {
        if (metrics) mem_free(metrics);
        free_document(doc);
        return ItemNull;
    }
    RootFrame roots(2);
    Rooted<Item> result(roots, radiant_array_new_item((int)count));
    Rooted<Item> box(roots, ItemNull);
    for (size_t index = 0; index < count; index++) {
        box.set(radiant_text_measurement(&metrics[index], false));
        radiant_array_push_item(result.get(), box.get());
    }
    if (metrics) mem_free(metrics);
    free_document(doc);
    return result.get();
}

RADIANT_C_API Item fn_radiant_box(Item node_item) {
    DomNode* node = radiant_dom_node_from_item(node_item, "BOX");
    if (!node || node->view_type == RDT_VIEW_NONE) return ItemNull;
    RadiantVelmtBox box;
    box.x = node->x;
    box.y = node->y;
    box.width = node->width;
    box.height = node->height;
    RootFrame roots(1);
    Rooted<Item> rooted_obj(roots, radiant_layout_box_item(&box));
    // The compatibility aliases allocate boxed floats; retain the VMap owner
    // across both writes instead of appending through a stale moved header.
    radiant_rooted_obj_set(rooted_obj, "wd", radiant_float_item(box.width));
    radiant_rooted_obj_set(rooted_obj, "hg", radiant_float_item(box.height));
    return rooted_obj.get();
}

RADIANT_C_API Item fn_radiant_poc_attr(Item path_item) {
    DomDocument* doc = radiant_load_html_document(fn_to_cstr(path_item), "POC");
    if (!doc || !doc->root) return ItemNull;

    doc->root->set_attribute("data-poc", "ok");
    Item result = radiant_string_item(doc->root->get_attribute("data-poc"));
    free_document(doc);
    return result;
}

RADIANT_C_API Item fn_radiant_velmt_tag(Item velmt_item) {
    return radiant_obj_get_alias(velmt_item, "tag", "node_name");
}

RADIANT_C_API Item fn_radiant_velmt_index(Item velmt_item) {
    return radiant_obj_get(velmt_item, "index");
}

RADIANT_C_API Item fn_radiant_velmt_id(Item velmt_item) {
    return radiant_obj_get(velmt_item, "id");
}

static Item radiant_velmt_attr_or(Item velmt_item, Item name_item, Item default_item) {
    Item attrs = radiant_obj_get(velmt_item, "attrs");
    const char* name = fn_to_cstr(name_item);
    if (!name || name[0] == '\0') return default_item;
    Item value = radiant_obj_get(attrs, name);
    return radiant_item_is_missing(value) ? default_item : value;
}

RADIANT_C_API Item fn_radiant_velmt_attr(Item velmt_item, Item name_item) {
    return radiant_velmt_attr_or(velmt_item, name_item, ItemNull);
}

RADIANT_C_API Item fn_radiant_velmt_attr_or(Item velmt_item, Item name_item, Item default_item) {
    return radiant_velmt_attr_or(velmt_item, name_item, default_item);
}

RADIANT_C_API Item fn_radiant_velmt_width(Item velmt_item) {
    return radiant_obj_get_alias(velmt_item, "width", "wd");
}

RADIANT_C_API Item fn_radiant_velmt_height(Item velmt_item) {
    return radiant_obj_get_alias(velmt_item, "height", "hg");
}

RADIANT_C_API Item fn_radiant_velmt_box(Item velmt_item) {
    return radiant_obj_get(velmt_item, "box");
}

RADIANT_C_API Item fn_radiant_velmt_children(Item velmt_item) {
    Item children = radiant_obj_get(velmt_item, "children");
    return radiant_item_is_missing(children) ? ItemNull : children;
}

RADIANT_C_API Item fn_radiant_velmt_text(Item velmt_item) {
    Item text = radiant_obj_get(velmt_item, "text");
    return radiant_item_is_missing(text) ? radiant_string_item("") : text;
}

static Item radiant_velmt_style_or(Item velmt_item, Item name_item, Item default_item) {
    Item style = radiant_obj_get(velmt_item, "style");
    const char* name = fn_to_cstr(name_item);
    if (!name || name[0] == '\0') return default_item;
    Item value = radiant_obj_get(style, name);
    return radiant_item_is_missing(value) ? default_item : value;
}

RADIANT_C_API Item fn_radiant_velmt_style(Item velmt_item, Item name_item) {
    return radiant_velmt_style_or(velmt_item, name_item, ItemNull);
}

RADIANT_C_API Item fn_radiant_velmt_style_or(Item velmt_item, Item name_item, Item default_item) {
    return radiant_velmt_style_or(velmt_item, name_item, default_item);
}

RADIANT_C_API Item fn_radiant_velmt_margin(Item velmt_item) {
    return radiant_obj_get(velmt_item, "margin");
}

RADIANT_C_API Item fn_radiant_velmt_border(Item velmt_item) {
    return radiant_obj_get(velmt_item, "border");
}

RADIANT_C_API Item fn_radiant_velmt_padding(Item velmt_item) {
    return radiant_obj_get(velmt_item, "padding");
}

RADIANT_C_API Item fn_radiant_with_content(Item element, Item children) {
    return radiant_host_api->value->element_with_content(element, children);
}

RADIANT_C_API Item fn_radiant_present_content(Item element, Item children) {
    return radiant_host_api->value->element_present_content(element, children);
}

static int radiant_module_init(const JubeHostAPI* host) {
    if (!host || host->api_version != JUBE_HOST_API_VERSION ||
        !host->gc || !host->value || !host->value->element_with_content || !host->value->element_present_content ||
        !host->script || !host->dom_catalog || !host->realm) {
        log_error("JUBE_RADIANT: missing host API during module init");
        return -1;
    }
    radiant_host_api = host;
    log_info("JUBE_RADIANT: static radiant module initialized");
    return 0;
}

static void radiant_module_shutdown(void) {
    custom_layout_registry_clear();
    radiant_host_api = nullptr;
}

#define RADIANT_READONLY_INDEXED (JUBE_TYPE_NON_OWNING_HOST | JUBE_TYPE_INDEXED_READONLY)
static void radiant_broadcast_destroy(void* data) {
    radiant_host_api->dom_catalog->broadcast_destroy(data);
}

static const JubeTypeDef radiant_types[] = {
    {"dom_node", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
    {"range", JUBE_TYPE_NON_OWNING_HOST, NULL, NULL},
    {"selection", JUBE_TYPE_NON_OWNING_HOST, NULL, NULL},
    // DOM3: style hosts are record-driven; no hand-written host ops remain
    {"inline_style", RADIANT_READONLY_INDEXED | JUBE_TYPE_NATIVE_NAMED | JUBE_TYPE_JS_EXACT_NAMES, NULL, NULL},
    {"computed_style", RADIANT_READONLY_INDEXED | JUBE_TYPE_NATIVE_NAMED | JUBE_TYPE_JS_EXACT_NAMES, NULL, NULL},
    {"stylesheet", JUBE_TYPE_NON_OWNING_HOST | JUBE_TYPE_NATIVE_INDEXED, NULL, NULL},
    {"css_rule", JUBE_TYPE_NON_OWNING_HOST, NULL, NULL},
    {"rule_style_decl", RADIANT_READONLY_INDEXED, NULL, NULL},
    {"document", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
    {"foreign_document", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
    {"velmt", JUBE_TYPE_OWNING_NATIVE, &radiant_layout_velmt_vtable,
     radiant_velmt_host_destroy, JUBE_CARRIER_VELMT},
    {"character_data", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
    {"svg_element", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
    {"input_element", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
    {"select_element", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
    {"textarea_element", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
    {"option_element", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
    {"html_element", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
    {"event", JUBE_TYPE_OWNING_NATIVE, NULL, radiant_dom_event_destroy},
    {"node_list", RADIANT_READONLY_INDEXED, &dom_child_collection_varray_vtable, NULL,
     JUBE_CARRIER_VARRAY},
    {"html_collection", RADIANT_READONLY_INDEXED, &dom_child_collection_varray_vtable, NULL,
     JUBE_CARRIER_VARRAY},
    {"html_options_collection", JUBE_TYPE_NON_OWNING_HOST,
     &dom_child_collection_varray_vtable, NULL, JUBE_CARRIER_VARRAY},
    {"html_form_controls_collection", RADIANT_READONLY_INDEXED,
     &dom_child_collection_varray_vtable, NULL, JUBE_CARRIER_VARRAY},
    {"named_node_map", RADIANT_READONLY_INDEXED,
     &dom_child_collection_varray_vtable, NULL, JUBE_CARRIER_VARRAY},
    {"dom_token_list", RADIANT_READONLY_INDEXED,
     &dom_child_collection_varray_vtable, NULL, JUBE_CARRIER_VARRAY},
    {"radio_node_list", RADIANT_READONLY_INDEXED,
     &dom_static_varray_vtable, NULL, JUBE_CARRIER_VARRAY},
    {"dom_rect_list", RADIANT_READONLY_INDEXED,
     &dom_static_varray_vtable, NULL, JUBE_CARRIER_VARRAY},
    {"style_sheet_list", RADIANT_READONLY_INDEXED,
     &dom_cssom_collection_varray_vtable, NULL, JUBE_CARRIER_VARRAY},
    {"css_rule_list", RADIANT_READONLY_INDEXED,
     &dom_cssom_collection_varray_vtable, NULL, JUBE_CARRIER_VARRAY},
    {"css_grouping_rule", JUBE_TYPE_NON_OWNING_HOST, NULL, NULL},
    {"css_condition_rule", JUBE_TYPE_NON_OWNING_HOST, NULL, NULL},
#define CSS_RULE_INTERFACE(kind, name, base, legacy, host, host_base, shape) \
    {#host, JUBE_TYPE_NON_OWNING_HOST, NULL, NULL},
#define CSS_RULE_INTERFACE_ALIAS(...)
#include "lambda/input/css/css_rule_interfaces.def"
#undef CSS_RULE_INTERFACE_ALIAS
#undef CSS_RULE_INTERFACE
#define CSS_DECLARATION_INTERFACE(kind, name, host, metadata) \
    {#host, RADIANT_READONLY_INDEXED | JUBE_TYPE_NATIVE_NAMED | JUBE_TYPE_JS_EXACT_NAMES, NULL, NULL},
#include "lambda/input/css/css_declaration_interfaces.def"
#undef CSS_DECLARATION_INTERFACE
    {"validity_state", JUBE_TYPE_NON_OWNING_HOST, NULL, NULL},
    {"broadcast_channel", JUBE_TYPE_OWNING_NATIVE, NULL, radiant_broadcast_destroy},
    {"attr", JUBE_TYPE_NON_OWNING_HOST, &radiant_dom_node_velmt_vtable, NULL,
     JUBE_CARRIER_VELMT},
};
#undef RADIANT_READONLY_INDEXED

RADIANT_C_API const void* radiant_dom_node_host_type(void) {
    return &radiant_types[0];
}

RADIANT_C_API const void* radiant_dom_attr_host_type(void) {
    return &radiant_types[sizeof(radiant_types) / sizeof(radiant_types[0]) - 1];
}

RADIANT_C_API const void* radiant_dom_range_host_type(void) {
    return &radiant_types[1];
}

RADIANT_C_API const void* radiant_dom_selection_host_type(void) {
    return &radiant_types[2];
}

RADIANT_C_API const void* radiant_dom_inline_style_host_type(void) {
    return &radiant_types[3];
}

RADIANT_C_API const void* radiant_dom_computed_style_host_type(void) {
    return &radiant_types[4];
}

RADIANT_C_API const void* radiant_dom_stylesheet_host_type(void) {
    return &radiant_types[5];
}

RADIANT_C_API const void* radiant_dom_css_rule_host_type(void) {
    return &radiant_types[6];
}

RADIANT_C_API const void* radiant_dom_rule_style_decl_host_type(void) {
    return &radiant_types[7];
}

RADIANT_C_API const void* radiant_dom_document_host_type(void) {
    return &radiant_types[8];
}

RADIANT_C_API const void* radiant_dom_foreign_document_host_type(void) {
    return &radiant_types[9];
}

RADIANT_C_API const void* radiant_velmt_host_type(void) {
    return &radiant_types[10];
}

RADIANT_C_API const void* radiant_dom_character_data_host_type(void) {
    return &radiant_types[11];
}

RADIANT_C_API const void* radiant_dom_svg_element_host_type(void) {
    return &radiant_types[12];
}

RADIANT_C_API const void* radiant_dom_input_element_host_type(void) {
    return &radiant_types[13];
}

RADIANT_C_API const void* radiant_dom_select_element_host_type(void) {
    return &radiant_types[14];
}

RADIANT_C_API const void* radiant_dom_textarea_element_host_type(void) {
    return &radiant_types[15];
}

RADIANT_C_API const void* radiant_dom_option_element_host_type(void) {
    return &radiant_types[16];
}

RADIANT_C_API const void* radiant_dom_html_element_host_type(void) {
    return &radiant_types[17];
}

RADIANT_C_API const void* radiant_dom_event_host_type(void) {
    return &radiant_types[18];
}

RADIANT_C_API const void* radiant_dom_node_list_host_type(void) {
    return &radiant_types[19];
}

RADIANT_C_API const void* radiant_dom_html_collection_host_type(void) {
    return &radiant_types[20];
}

RADIANT_C_API const void* radiant_dom_html_options_collection_host_type(void) {
    return &radiant_types[21];
}

RADIANT_C_API const void* radiant_dom_html_form_controls_collection_host_type(void) {
    return &radiant_types[22];
}

RADIANT_C_API const void* radiant_dom_named_node_map_host_type(void) {
    return &radiant_types[23];
}

RADIANT_C_API const void* radiant_dom_token_list_host_type(void) {
    return &radiant_types[24];
}

RADIANT_C_API const void* radiant_dom_radio_node_list_host_type(void) {
    return &radiant_types[25];
}

RADIANT_C_API const void* radiant_dom_rect_list_host_type(void) {
    return &radiant_types[26];
}

RADIANT_C_API const void* radiant_dom_style_sheet_list_host_type(void) {
    return &radiant_types[27];
}

RADIANT_C_API const void* radiant_dom_css_rule_list_host_type(void) {
    return &radiant_types[28];
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wcast-function-type-mismatch"
static Item radiant_scene_operation(Item node,Item request,Item (*operate)(DomElement*,Item)) {
    RootFrame roots(2);Rooted<Item> receiver(roots,node),operation(roots,request);
    auto* element=(DomElement*)radiant_dom_unwrap_node(receiver.get());
    if(!element||!element->is_element())return err2it_or_error(err_create_heap(ERR_INVALID_OPERATION,"radiant scene operation: requires a scene DOM node",nullptr));
    return operate(element,operation.get());
}
static Item fn_radiant_physics(Item node,Item request) {return radiant_scene_operation(node,request,scene3d_physics_control);}
static Item fn_radiant_scene(Item node,Item request) {return radiant_scene_operation(node,request,scene3d_control);}
static const JubeFuncDef radiant_functions[] = {
    {"set_chinese_ime", "pn(n: any, enabled: bool) -> bool", (fn_ptr)fn_radiant_set_chinese_ime, JUBE_FN_NONE,
     "Item fn_radiant_set_chinese_ime(Item n, Item enabled)", (fn_ptr)fn_radiant_set_chinese_ime},
    {"pdf_walk", "fn(path: string, options: map, callback: fn, schemas: map) -> any", (fn_ptr)fn_radiant_pdf_walk, JUBE_FN_NONE,
     "Item fn_radiant_pdf_walk(Item path, Item options, Item callback, Item schemas)", (fn_ptr)fn_radiant_pdf_walk},
    {"pdf_walk_view", "fn(source: element, options: map, callback: fn, schemas: map) -> any", (fn_ptr)fn_radiant_pdf_walk_view, JUBE_FN_NONE,
     "Item fn_radiant_pdf_walk_view(Item source, Item options, Item callback, Item schemas)", (fn_ptr)fn_radiant_pdf_walk_view},
    {"pdf_walk_source", "fn(source: string, options: map, callback: fn, schemas: map) -> any", (fn_ptr)fn_radiant_pdf_walk_source, JUBE_FN_NONE,
     "Item fn_radiant_pdf_walk_source(Item source, Item options, Item callback, Item schemas)", (fn_ptr)fn_radiant_pdf_walk_source},
    {"pdf_glyph_path", "fn(context: element) -> any", (fn_ptr)fn_radiant_pdf_glyph_path, JUBE_FN_NONE,
     "Item fn_radiant_pdf_glyph_path(Item context)", (fn_ptr)fn_radiant_pdf_glyph_path},
    {"pdf_text_run", "fn(context: element) -> any", (fn_ptr)fn_radiant_pdf_text_run, JUBE_FN_NONE,
        "Item fn_radiant_pdf_text_run(Item context)", (fn_ptr)fn_radiant_pdf_text_run},
    {"pdf_clip_path", "fn(context: element) -> any", (fn_ptr)fn_radiant_pdf_clip_path, JUBE_FN_NONE,
     "Item fn_radiant_pdf_clip_path(Item context)", (fn_ptr)fn_radiant_pdf_clip_path},
    {"pdf_graphic", "fn(context: element) -> any", (fn_ptr)fn_radiant_pdf_graphic, JUBE_FN_NONE,
     "Item fn_radiant_pdf_graphic(Item context)", (fn_ptr)fn_radiant_pdf_graphic},
    {"pdf_image", "fn(context: element) -> any", (fn_ptr)fn_radiant_pdf_image, JUBE_FN_NONE,
     "Item fn_radiant_pdf_image(Item context)", (fn_ptr)fn_radiant_pdf_image},
    {"pdf_value", "fn(value: any) -> any", (fn_ptr)fn_radiant_pdf_value, JUBE_FN_NONE,
     "Item fn_radiant_pdf_value(Item value)", (fn_ptr)fn_radiant_pdf_value},
    {"pdf_object", "fn(dictionary: map) -> any", (fn_ptr)fn_radiant_pdf_object, JUBE_FN_NONE,
     "Item fn_radiant_pdf_object(Item dictionary)", (fn_ptr)fn_radiant_pdf_object},
    {"pdf_deflate", "fn(bytes: binary) -> any", (fn_ptr)fn_radiant_pdf_deflate, JUBE_FN_NONE,
     "Item fn_radiant_pdf_deflate(Item bytes)", (fn_ptr)fn_radiant_pdf_deflate},
    {"pdf_measure", "fn(content: any) -> any", (fn_ptr)fn_radiant_pdf_measure, JUBE_FN_NONE,
     "Item fn_radiant_pdf_measure(Item content)", (fn_ptr)fn_radiant_pdf_measure},
    {"image_job", "pn(owner: any, request: map) -> any^", (fn_ptr)fn_radiant_image_job, JUBE_FN_NONE,
     "Item fn_radiant_image_job(Item owner, Item request)", (fn_ptr)fn_radiant_image_job},
    {"physics", "pn(node: any, request: map) -> any", (fn_ptr)fn_radiant_physics, JUBE_FN_NONE,
     "Item fn_radiant_physics(Item node, Item request)", (fn_ptr)fn_radiant_physics},
    {"scene", "pn(node: any, request: map) -> any", (fn_ptr)fn_radiant_scene, JUBE_FN_NONE,
     "Item fn_radiant_scene(Item node, Item request)", (fn_ptr)fn_radiant_scene},
    {"with_content", "fn(source: element, children: array) -> element|error", (fn_ptr)fn_radiant_with_content, JUBE_FN_NONE,
     "Item fn_radiant_with_content(Item element, Item children)", (fn_ptr)fn_radiant_with_content},
    {"present_content", "fn(source: element, children: array) -> element|error", (fn_ptr)fn_radiant_present_content, JUBE_FN_NONE,
     "Item fn_radiant_present_content(Item element, Item children)", (fn_ptr)fn_radiant_present_content},
    // F5 editing waist — all offsets in codepoints
    {"free", "pn(node: dom_node) -> null", (fn_ptr)fn_radiant_free, JUBE_FN_NONE,
     "Item fn_radiant_free(Item node)", (fn_ptr)fn_radiant_free},
    {"layout", "pn(node: dom_node) -> bool", (fn_ptr)fn_radiant_layout, JUBE_FN_NONE,
     "Item fn_radiant_layout(Item node)", (fn_ptr)fn_radiant_layout},
    {"render_svg", "fn(html: string, width: int, height: int) -> string|null", (fn_ptr)fn_radiant_render_svg, JUBE_FN_NONE,
     "Item fn_radiant_render_svg(Item html, Item width, Item height)", (fn_ptr)fn_radiant_render_svg},
    {"export_document", "pn(html: string, destination: string, options: map) -> bool|string", (fn_ptr)fn_radiant_export_document, JUBE_FN_NONE,
     "Item fn_radiant_export_document(Item html, Item destination, Item options)", (fn_ptr)fn_radiant_export_document},
    {"geomap_validate_layer", "fn(layer: element) -> string|null", (fn_ptr)fn_radiant_geomap_validate_layer, JUBE_FN_NONE,
     "Item fn_radiant_geomap_validate_layer(Item layer)", (fn_ptr)fn_radiant_geomap_validate_layer},
    {"geomap_eval_layer", "fn(layer: element, feature: map, zoom: number) -> map|string", (fn_ptr)fn_radiant_geomap_eval_layer, JUBE_FN_NONE,
     "Item fn_radiant_geomap_eval_layer(Item layer, Item feature, Item zoom)", (fn_ptr)fn_radiant_geomap_eval_layer},
    {"geomap_eval_features", "fn(layer: element, features: array, zoom: number) -> array|string", (fn_ptr)fn_radiant_geomap_eval_features, JUBE_FN_NONE,
     "Item fn_radiant_geomap_eval_features(Item layer, Item features, Item zoom)", (fn_ptr)fn_radiant_geomap_eval_features},
    // committed geometry reads have the same colour as DOM getters (D7.1.1).
    {"local_point", "fn(node: any, x: number, y: number) -> array|null", (fn_ptr)fn_radiant_local_point, JUBE_FN_NONE,
     "Item fn_radiant_local_point(Item node, Item x, Item y)", (fn_ptr)fn_radiant_local_point},
    {"geomap_plan", "fn(model: element, width: number, height: number) -> any", (fn_ptr)fn_radiant_geomap_plan, JUBE_FN_NONE,
     "Item fn_radiant_geomap_plan(Item model, Item width, Item height)", (fn_ptr)fn_radiant_geomap_plan},
    {"geomap_snapshot", "fn(node: any) -> any", (fn_ptr)fn_radiant_geomap_snapshot, JUBE_FN_NONE,
     "Item fn_radiant_geomap_snapshot(Item node)", (fn_ptr)fn_radiant_geomap_snapshot},
    {"geomap_query_frame", "fn(frame: any, point: array, options: map) -> any", (fn_ptr)fn_radiant_geomap_query_frame, JUBE_FN_NONE,
     "Item fn_radiant_geomap_query_frame(Item frame, Item point, Item options)", (fn_ptr)fn_radiant_geomap_query_frame},
    {"geomap_query_displayed", "fn(node: any, point: array, options: map) -> any", (fn_ptr)fn_radiant_geomap_query_displayed, JUBE_FN_NONE,
     "Item fn_radiant_geomap_query_displayed(Item node, Item point, Item options)", (fn_ptr)fn_radiant_geomap_query_displayed},
    {"geomap_svg", "fn(model: element, width: number, height: number) -> string|null", (fn_ptr)fn_radiant_geomap_svg, JUBE_FN_NONE,
     "Item fn_radiant_geomap_svg(Item model, Item width, Item height)", (fn_ptr)fn_radiant_geomap_svg},
    {"measure_svg_text", "fn(html: string, width: int, height: int) -> array|null", (fn_ptr)fn_radiant_measure_svg_text, JUBE_FN_NONE,
     "Item fn_radiant_measure_svg_text(Item html, Item width, Item height)", (fn_ptr)fn_radiant_measure_svg_text},
    {"measure_text", "fn(requests: array, faces: array|null) -> array|null", (fn_ptr)fn_radiant_measure_text, JUBE_FN_NONE,
     "Item fn_radiant_measure_text(Item requests, Item faces)", (fn_ptr)fn_radiant_measure_text},
    {"font_metrics", "fn(style: map, faces: array|null) -> map|null", (fn_ptr)fn_radiant_font_metrics, JUBE_FN_NONE,
     "Item fn_radiant_font_metrics(Item style, Item faces)", (fn_ptr)fn_radiant_font_metrics},
    {"math_metrics", "fn(style: map, codepoints: array, faces: array|null) -> map|null", (fn_ptr)fn_radiant_math_metrics, JUBE_FN_NONE,
     "Item fn_radiant_math_metrics(Item style, Item codepoints, Item faces)", (fn_ptr)fn_radiant_math_metrics},
    {"image_metrics", "fn(data: binary) -> map|null", (fn_ptr)fn_radiant_image_metrics, JUBE_FN_NONE,
     "Item fn_radiant_image_metrics(Item data)", (fn_ptr)fn_radiant_image_metrics},
    // Lambda_Pkg_Paint PT15: pure paint kernels over tiled typed-array layers
    {"paint_dabs", "fn(layer: map, dabs: any, options: map|null) -> map", (fn_ptr)fn_radiant_paint_dabs, JUBE_FN_NONE,
     "Item fn_radiant_paint_dabs(Item layer, Item dabs, Item options)", (fn_ptr)fn_radiant_paint_dabs},
    {"paint_stroke", "pn(var layer: map, dabs: any, options: map|null) -> map", (fn_ptr)fn_radiant_paint_stroke, JUBE_FN_NONE,
     "Item fn_radiant_paint_stroke(Item* layer, Item dabs, Item options)", (fn_ptr)fn_radiant_paint_stroke},
    {"paint_wash", "fn(source: map, coverage: map, options: map) -> map", (fn_ptr)fn_radiant_paint_wash, JUBE_FN_NONE,
     "Item fn_radiant_paint_wash(Item source, Item coverage, Item options)", (fn_ptr)fn_radiant_paint_wash},
    {"paint_import", "fn(layer: map, pixels: any, options: map|null) -> map", (fn_ptr)fn_radiant_paint_import, JUBE_FN_NONE,
     "Item fn_radiant_paint_import(Item layer, Item pixels, Item options)", (fn_ptr)fn_radiant_paint_import},
    {"paint_present", "fn(layer: map, options: map|null) -> any", (fn_ptr)fn_radiant_paint_present, JUBE_FN_READS_ARGS,
     "Item fn_radiant_paint_present(Item layer, Item options)", (fn_ptr)fn_radiant_paint_present},
    {"paint_sample", "fn(layer: map, x: float, y: float, radius: float) -> array", (fn_ptr)fn_radiant_paint_sample, JUBE_FN_READS_ARGS,
     "Item fn_radiant_paint_sample(Item layer, Item x, Item y, Item radius)", (fn_ptr)fn_radiant_paint_sample},
    {"paint_capabilities", "fn() -> map", (fn_ptr)fn_radiant_paint_capabilities, JUBE_FN_NONE,
     "Item fn_radiant_paint_capabilities(void)", (fn_ptr)fn_radiant_paint_capabilities},
    {"paint_tiles_encode", "fn(layer: map) -> binary", (fn_ptr)fn_radiant_paint_tiles_encode, JUBE_FN_READS_ARGS,
     "Item fn_radiant_paint_tiles_encode(Item layer)", (fn_ptr)fn_radiant_paint_tiles_encode},
    {"paint_tiles_decode", "fn(bytes: binary, layer: map) -> map", (fn_ptr)fn_radiant_paint_tiles_decode, JUBE_FN_READS_ARGS,
     "Item fn_radiant_paint_tiles_decode(Item bytes, Item layer)", (fn_ptr)fn_radiant_paint_tiles_decode},
    // M2: pigment drying (PE8) and bristle trails (PE10), pure and in place (PT7)
    {"paint_dried", "fn(layer: map, options: map|null) -> map", (fn_ptr)fn_radiant_paint_dried, JUBE_FN_NONE,
     "Item fn_radiant_paint_dried(Item layer, Item options)", (fn_ptr)fn_radiant_paint_dried},
    {"paint_dry", "pn(var layer: map, options: map|null) -> map", (fn_ptr)fn_radiant_paint_dry, JUBE_FN_NONE,
     "Item fn_radiant_paint_dry(Item* layer, Item options)", (fn_ptr)fn_radiant_paint_dry},
    {"paint_bristles", "fn(layer: map, path: any, state: any, options: map|null) -> map", (fn_ptr)fn_radiant_paint_bristles, JUBE_FN_NONE,
     "Item fn_radiant_paint_bristles(Item layer, Item path, Item state, Item options)", (fn_ptr)fn_radiant_paint_bristles},
    {"paint_bristle_stroke", "pn(var layer: map, path: any, state: any, options: map|null) -> map", (fn_ptr)fn_radiant_paint_bristle_stroke, JUBE_FN_NONE,
     "Item fn_radiant_paint_bristle_stroke(Item* layer, Item path, Item state, Item options)", (fn_ptr)fn_radiant_paint_bristle_stroke},
    {"paint_wet_cells", "fn(cells: any) -> any", (fn_ptr)fn_radiant_paint_wet_cells, JUBE_FN_READS_ARGS,
     "Item fn_radiant_paint_wet_cells(Item cells)", (fn_ptr)fn_radiant_paint_wet_cells},
    {"paint_wet_present", "fn(cells: any, layer: map, options: map) -> any", (fn_ptr)fn_radiant_paint_wet_present, JUBE_FN_READS_ARGS,
     "Item fn_radiant_paint_wet_present(Item cells, Item layer, Item options)", (fn_ptr)fn_radiant_paint_wet_present},
    {"paint_wet_layout", "fn(pigments: int) -> map", (fn_ptr)fn_radiant_paint_wet_layout, JUBE_FN_READS_ARGS,
     "Item fn_radiant_paint_wet_layout(Item pigments)", (fn_ptr)fn_radiant_paint_wet_layout},
    {"paint_wet_step", "pn(var cells: any, options: map) -> map", (fn_ptr)fn_radiant_paint_wet_step, JUBE_FN_NONE,
     "Item fn_radiant_paint_wet_step(Item* cells, Item options)", (fn_ptr)fn_radiant_paint_wet_step},
    {"paint_wet_dabs", "pn(var cells: any, dabs: any, options: map) -> map", (fn_ptr)fn_radiant_paint_wet_dabs, JUBE_FN_NONE,
     "Item fn_radiant_paint_wet_dabs(Item* cells, Item dabs, Item options)", (fn_ptr)fn_radiant_paint_wet_dabs},
    {"paint_wet_bristles", "pn(var cells: any, path: any, state: any, options: map) -> map", (fn_ptr)fn_radiant_paint_wet_bristles, JUBE_FN_NONE,
     "Item fn_radiant_paint_wet_bristles(Item* cells, Item path, Item state, Item options)", (fn_ptr)fn_radiant_paint_wet_bristles},
    {"paint_wet_deposit", "pn(var layer: map, var cells: any, options: map) -> map", (fn_ptr)fn_radiant_paint_wet_deposit, JUBE_FN_NONE,
     "Item fn_radiant_paint_wet_deposit(Item* layer, Item* cells, Item options)", (fn_ptr)fn_radiant_paint_wet_deposit},
    {"graphemes", "fn(text: string) -> array|null", (fn_ptr)fn_radiant_graphemes, JUBE_FN_NONE,
     "Item fn_radiant_graphemes(Item text)", (fn_ptr)fn_radiant_graphemes},
    {"measure_html", "fn(html: string, width: int, height: int) -> array|null", (fn_ptr)fn_radiant_measure_html, JUBE_FN_NONE,
     "Item fn_radiant_measure_html(Item html, Item width, Item height)", (fn_ptr)fn_radiant_measure_html},
    {"box", "fn(node: dom_node) -> map|null", (fn_ptr)fn_radiant_box, JUBE_FN_NONE,
     "Item fn_radiant_box(Item node)", (fn_ptr)fn_radiant_box},
    {"poc_attr", "fn(path: string) -> string", (fn_ptr)fn_radiant_poc_attr, JUBE_FN_NONE,
     "Item fn_radiant_poc_attr(Item path)", (fn_ptr)fn_radiant_poc_attr},
    {"velmt_index", "fn(velmt: velmt) -> int|null", (fn_ptr)fn_radiant_velmt_index, JUBE_FN_NONE,
     "Item fn_radiant_velmt_index(Item velmt)", (fn_ptr)fn_radiant_velmt_index},
    {"velmt_tag", "fn(velmt: velmt) -> string|null", (fn_ptr)fn_radiant_velmt_tag, JUBE_FN_NONE,
     "Item fn_radiant_velmt_tag(Item velmt)", (fn_ptr)fn_radiant_velmt_tag},
    {"velmt_id", "fn(velmt: velmt) -> string|null", (fn_ptr)fn_radiant_velmt_id, JUBE_FN_NONE,
     "Item fn_radiant_velmt_id(Item velmt)", (fn_ptr)fn_radiant_velmt_id},
    {"velmt_attr", "fn(velmt: velmt, name: string) -> any", (fn_ptr)fn_radiant_velmt_attr, JUBE_FN_NONE,
     "Item fn_radiant_velmt_attr(Item velmt, Item name)", (fn_ptr)fn_radiant_velmt_attr},
    {"velmt_attr_or", "fn(velmt: velmt, name: string, default_value: any) -> any", (fn_ptr)fn_radiant_velmt_attr_or, JUBE_FN_NONE,
     "Item fn_radiant_velmt_attr_or(Item velmt, Item name, Item default_value)", (fn_ptr)fn_radiant_velmt_attr_or},
    {"velmt_width", "fn(velmt: velmt) -> float|null", (fn_ptr)fn_radiant_velmt_width, JUBE_FN_NONE,
     "Item fn_radiant_velmt_width(Item velmt)", (fn_ptr)fn_radiant_velmt_width},
    {"velmt_height", "fn(velmt: velmt) -> float|null", (fn_ptr)fn_radiant_velmt_height, JUBE_FN_NONE,
     "Item fn_radiant_velmt_height(Item velmt)", (fn_ptr)fn_radiant_velmt_height},
    {"velmt_box", "fn(velmt: velmt) -> map|null", (fn_ptr)fn_radiant_velmt_box, JUBE_FN_NONE,
     "Item fn_radiant_velmt_box(Item velmt)", (fn_ptr)fn_radiant_velmt_box},
    {"velmt_children", "fn(velmt: velmt) -> array|null", (fn_ptr)fn_radiant_velmt_children, JUBE_FN_NONE,
     "Item fn_radiant_velmt_children(Item velmt)", (fn_ptr)fn_radiant_velmt_children},
    {"velmt_text", "fn(velmt: velmt) -> string", (fn_ptr)fn_radiant_velmt_text, JUBE_FN_NONE,
     "Item fn_radiant_velmt_text(Item velmt)", (fn_ptr)fn_radiant_velmt_text},
    {"velmt_style", "fn(velmt: velmt, name: string) -> any", (fn_ptr)fn_radiant_velmt_style, JUBE_FN_NONE,
     "Item fn_radiant_velmt_style(Item velmt, Item name)", (fn_ptr)fn_radiant_velmt_style},
    {"velmt_style_or", "fn(velmt: velmt, name: string, default_value: any) -> any", (fn_ptr)fn_radiant_velmt_style_or, JUBE_FN_NONE,
     "Item fn_radiant_velmt_style_or(Item velmt, Item name, Item default_value)", (fn_ptr)fn_radiant_velmt_style_or},
    {"velmt_margin", "fn(velmt: velmt) -> map|null", (fn_ptr)fn_radiant_velmt_margin, JUBE_FN_NONE,
     "Item fn_radiant_velmt_margin(Item velmt)", (fn_ptr)fn_radiant_velmt_margin},
    {"velmt_border", "fn(velmt: velmt) -> map|null", (fn_ptr)fn_radiant_velmt_border, JUBE_FN_NONE,
     "Item fn_radiant_velmt_border(Item velmt)", (fn_ptr)fn_radiant_velmt_border},
    {"velmt_padding", "fn(velmt: velmt) -> map|null", (fn_ptr)fn_radiant_velmt_padding, JUBE_FN_NONE,
     "Item fn_radiant_velmt_padding(Item velmt)", (fn_ptr)fn_radiant_velmt_padding},
};
#pragma clang diagnostic pop

// DOM3 declared interface + binding tables (radiant_dom_iface.cpp)
extern const char radiant_dom_interface_decl[];
extern const JubeTypeBinding radiant_dom_type_bindings[];
extern const int32_t radiant_dom_type_binding_count;

static const JubeModuleRequirements radiant_requirements = {
    sizeof(JubeModuleRequirements), JUBE_HOST_API_VERSION, sizeof(JubeHostAPI),
    0, 0, 0, 0, sizeof(JubeHostValueAPI), sizeof(JubeHostScriptAPI), 0,
};

static const JubeModuleDef radiant_module = {
    JUBE_ABI_VERSION,
    sizeof(JubeModuleDef),
    "radiant",
    "0.3.0",
    "Radiant DOM and layout access",
    radiant_types,
    (int32_t)(sizeof(radiant_types) / sizeof(radiant_types[0])),
    radiant_functions,
    (int32_t)(sizeof(radiant_functions) / sizeof(radiant_functions[0])),
    NULL,
    0,
    radiant_module_init,
    radiant_module_shutdown,
    radiant_dom_interface_decl,
    radiant_dom_type_bindings,
    radiant_dom_type_binding_count,
    NULL,
    NULL,
    &radiant_requirements,
};

extern "C" void dom_webgl_register_static(void);
extern "C" void radiant_animation_register_static(void);

// Registration precedes module init: importing dom alone still needs native
// providers, including on cold workers (D9.4.3–D9.4.4, D9.5.6).
static const DomCanvasEngineOps radiant_canvas_operations = {
#define RADIANT_CANVAS_ENTRY(result, name, parameters) radiant_canvas_##name,
    DOM_CANVAS_ENGINE_OPERATIONS(RADIANT_CANVAS_ENTRY)
#undef RADIANT_CANVAS_ENTRY
};
static const DomWebGlEngineOps radiant_webgl_operations = {
#define RADIANT_WEBGL_ENTRY(result, name, parameters) radiant_webgl_##name,
    WEBGL_ENGINE_OPERATIONS(RADIANT_WEBGL_ENTRY)
#undef RADIANT_WEBGL_ENTRY
};
static bool radiant_style_focus_is_hidden(DomElement* element) {
    return view_focus_is_hidden(static_cast<View*>(element));
}

static const DomStyleEngineOps radiant_style_operations = {
    dom_ensure_computed,
    css_prop_serialize_computed_value,
    css_prop_serialize_custom_property,
    css_compute_element_custom_property,
    css_transition_capture_before_change,
    radiant_set_cssom_used_value_sync,
    radiant_style_focus_is_hidden
};

// the runtime borrows document/node identities; the renderer owns interaction state.
static DocState* radiant_host_document_state(void* document) {
    DomDocument* doc = (DomDocument*)document;
    return doc ? doc->state : nullptr;
}
static bool radiant_host_state_bool(void* state_pointer, void* node, const char* name) {
    DocState* state = (DocState*)state_pointer;
    return state && node && name && state_get_bool(state, node, name);
}
static void radiant_host_document_request_repaint(void* document) {
    doc_state_request_repaint(radiant_host_document_state(document));
}
static void radiant_host_document_clear_reflow(void* document) {
    doc_state_clear_reflow(radiant_host_document_state(document));
}

static bool radiant_host_layout_document(void* ui_context, void* document, bool is_reflow) {
    if (!ui_context || !document) return false;
    return layout_update_document((UiContext*)ui_context, (DomDocument*)document);
}
static float radiant_host_element_effective_zoom(void* element) {
    return layout_effective_zoom((DomNode*)element);
}
static bool radiant_host_element_has_vertical_rl_flow(void* element) {
    return layout_element_writing_mode((DomElement*)element) == WM_VERTICAL_RL;
}
static CssEnum radiant_host_element_specified_keyword(void* element, CssPropertyCode property, CssEnum fallback) {
    return layout_specified_keyword((DomElement*)element, property, fallback);
}
static DomElement* radiant_host_prepare_children_mutation(DomElement* element, DomNode* changed_child) {
    return radiant_dom_prepare_children_mutation(element, changed_child);
}

// provider calls finish with the renderer's state/value owners before borrowed arguments expire (D5.5.1).
static bool radiant_host_control_is_disabled(void* state, void* element) {
    return form_control_is_disabled((DocState*)state, (View*)element);
}
static void radiant_host_control_focus_programmatic(void* state, void* element, bool from_keyboard) {
    focus_set_programmatic((DocState*)state, (View*)element, from_keyboard);
}
static bool radiant_host_control_store_text(void* state, void* element, const char* value,
    uint32_t bytes, uint32_t utf16_units) {
    return form_control_store_text_value((DocState*)state, (View*)element, value, bytes, utf16_units);
}
static void radiant_host_control_invalidate_behavior(void* state, void* element) {
    form_control_invalidate_behavior_init((DocState*)state, (View*)element);
}
static void radiant_host_control_open_dropdown(void* state, void* element) {
    doc_state_open_dropdown((DocState*)state, (View*)element);
}
static bool radiant_host_scroll_begin_smooth(void* state, void* element, void* pane, float x, float y) {
    return scroll_state_begin_smooth_for_view((DocState*)state, (View*)element, pane, x, y);
}
static void radiant_host_scroll_cancel_smooth(void* state, void* element) {
    scroll_state_cancel_smooth_for_view((DocState*)state, (View*)element);
}
static bool radiant_host_document_tick_smooth_scroll(void* document, double now) {
    return scroll_smooth_tick_document((DomDocument*)document, now);
}
static bool radiant_host_document_tick_animation(void* document, double now, void* dirty_tracker) {
    return radiant_tick_document_animation_scheduler((DomDocument*)document, now, (DirtyTracker*)dirty_tracker);
}

static void radiant_host_store_point(RdtLogicalPoint point, float* x, float* y) {
    if (x) *x = point.x;
    if (y) *y = point.y;
}
static void radiant_host_node_document_origin(DomNode* node, float* x, float* y) {
    radiant_host_store_point(view_geometry_node_document_origin(node), x, y);
}
static void radiant_host_child_content_origin(DomNode* node, float parent_x, float parent_y, float* x, float* y) {
    radiant_host_store_point(view_geometry_child_content_origin(node, {parent_x, parent_y}), x, y);
}
static bool radiant_host_text_contains_point(DomNode* node, float x, float y, float parent_x, float parent_y) {
    // DOM hit callers need only containment; the transient text rectangle stays inside its native owner.
    ViewGeometryTextHit hit = {};
    return view_geometry_find_text_at(node, {x, y}, {parent_x, parent_y}, false, &hit);
}
static bool radiant_host_foreign_object_matrix(DomNode* node, void* matrix, bool include_self) {
    return view_get_foreign_object_matrix(node, (RdtMatrix*)matrix, include_self);
}

static DomNode* radiant_host_svg_style_parent(DomNode* node, const void* scope) {
    return svg_dom_style_parent(node, (const SvgDomStyleScope*)scope);
}
static const char* radiant_host_svg_property(DomElement* element, const char* name, bool inherits,
        char* buffer, size_t capacity, bool* from_css, char** owned, DomElement** declaring, const void* scope) {
    return svg_get_dom_presentation_property(element, name, inherits, buffer, capacity,
        from_css, owned, declaring, (const SvgDomStyleScope*)scope);
}
static bool radiant_host_svg_append_shape(DomElement* element, RdtPath* path, const void* lengths) {
    return svg_append_basic_shape_path(element, path, (const SvgLengthContext*)lengths);
}
static RdtPath* radiant_host_svg_text_path(DomElement* element, const void* lengths, void* fonts) {
    return svg_text_geometry_path(element, (const SvgLengthContext*)lengths, (FontContext*)fonts);
}
static bool radiant_host_svg_clip_contains(DomElement* element, const void* lengths, void* fonts,
        const RdtMatrix* frame, SvgPathContainsFn contains, const RdtLogicalPoint* point, const void* scope) {
    return svg_dom_clip_contains_point(element, (const SvgLengthContext*)lengths, (FontContext*)fonts,
        frame, contains, point, (const SvgDomStyleScope*)scope);
}
static bool radiant_host_element_client_frame(DomNode* node, RdtMatrix* matrix, float* x, float* y) {
    // snapshot the projected frame and its CSS-plane origin together at the engine owner (D9.1.3).
    if (!node || !matrix || !view_get_client_matrix(node, matrix)) return false;
    auto origin = view_geometry_block_viewport_origin(node);
    if (x) *x = origin.x;
    if (y) *y = origin.y;
    return true;
}

// Native defaults remain engine-owned; callers borrow them during a synchronous DOM operation.
static const BoundaryProp* radiant_host_boundary_property(const DomElement* element) {
    return element ? element->boundary() : nullptr;
}
static const ScrollProp* radiant_host_scroll_property(const DomElement* element) {
    return element ? element->scroll() : nullptr;
}
static const PositionProp* radiant_host_position_property(const DomElement* element) {
    return element ? element->positionp() : nullptr;
}
static const EmbedStyle* radiant_host_embed_property(const DomElement* element) {
    return element ? element->embedp() : nullptr;
}

static const DomHostEngineOps radiant_host_operations = {
    fn_radiant_request_frame,
    fn_radiant_cancel_frame,
    fn_radiant_viewport_size,
    fn_radiant_watch_window,
    fn_radiant_history_traverse,
    fn_radiant_media_info,
    fn_radiant_media_command,
    fn_radiant_clear_editing_focus,
    fn_radiant_dom_edit_target,
    radiant_dom_query_command,
    radiant_dom_set_design_mode,
    radiant_host_state_bool,
    radiant_host_document_request_repaint,
    radiant_queue_scroll_into_view,
    radiant_host_document_clear_reflow,
    radiant_host_layout_document,
    radiant_host_element_effective_zoom,
    radiant_host_element_has_vertical_rl_flow,
    radiant_host_element_specified_keyword,
    radiant_host_prepare_children_mutation,
    radiant_host_control_is_disabled,
    radiant_host_control_focus_programmatic,
    radiant_change_document_focus,
    radiant_host_control_store_text,
    radiant_host_control_invalidate_behavior,
    radiant_host_control_open_dropdown,
    radiant_host_scroll_begin_smooth,
    radiant_host_scroll_cancel_smooth,
    radiant_host_document_tick_smooth_scroll,
    radiant_host_document_tick_animation,
    svg_animation_pause,
    svg_animation_value,
    svg_animation_paused,
    svg_animation_set_time,
    svg_animation_attribute,
    svg_animation_begin_end,
    svg_animation_use_event,
    svg_animation_start_time,
    svg_animation_use_source,
    svg_animation_is_sampling,
    svg_animation_current_time,
    svg_animation_target_element,
    svg_animation_simple_duration,
    radiant_dispatch_event_sim_touch,
    svg_animation_source_enter,
    svg_animation_source_leave,
    radiant_host_node_document_origin,
    radiant_host_child_content_origin,
    radiant_host_text_contains_point,
    radiant_host_foreign_object_matrix,
    view_get_visual_bounds,
    radiant_host_svg_style_parent,
    radiant_host_svg_property,
    radiant_host_svg_append_shape,
    radiant_host_svg_text_path,
    radiant_host_svg_clip_contains,
    css_web_animation_create,
    css_web_animation_current_time,
    css_web_animation_is_relevant,
    css_web_animation_play,
    css_web_animation_pause,
    css_web_animation_set_current_time,
    css_web_animation_cancel,
    dom_range_adopt_subtree,
    [](DomDocument*) {}, // required host ABI slot; endpoint setters maintain the holds
    dom_selection_collapse,
    dom_text_split_at,
    radiant_host_element_client_frame,
    dom_boundary_from_source_pos,
    editing_geometry_text_control_for_each_selection_rect,
    radiant_dom_url_attribute_get,
    radiant_host_boundary_property,
    radiant_host_scroll_property,
    radiant_host_position_property,
    radiant_host_embed_property,
    radiant_request_frame_once
};

static const DomCollectionHostTypes radiant_collection_types = {
#define RADIANT_COLLECTION_TYPE(name) radiant_dom_##name##_host_type(),
    DOM_COLLECTION_HOST_TYPES(RADIANT_COLLECTION_TYPE)
#undef RADIANT_COLLECTION_TYPE
};

static const DomEventHostOps radiant_event_host_operations = {
#define RADIANT_EVENT_HOST_ENTRY(result, name, parameters, arguments, absence) radiant_dom_event_##name,
    DOM_EVENT_RECORD_HOST_OPERATIONS(RADIANT_EVENT_HOST_ENTRY)
#undef RADIANT_EVENT_HOST_ENTRY
    radiant_dispatch_synthetic_dom_event,
    radiant_synthetic_dom_dispatch_is_reentry,
    radiant_author_template_dispatch_begin,
    radiant_author_template_dispatch_end
};

static bool radiant_document_cleanup_ready(void* document) {
    return document_runtime_cleanup_ready((DomDocument*)document);
}

static bool radiant_document_cleanup(void* document) {
    return free_document_profiled((DomDocument*)document, nullptr);
}

static const LambdaDocumentHostOps radiant_document_host_operations = {
    radiant_document_cleanup_ready,
    radiant_document_cleanup,
};

// The DOM adapter forwards its existing query to the native layout owner.
extern "C" bool dom_engine_layout_active(DomDocument* document) {
    return layout_is_active(document);
}

static bool lambda_radiant_document_clock(DomDocument* document, double* now_ms) {
    Runtime* runtime = dom_document_script_runtime(document);
    if (!runtime) {
        bool virtual_clock = js_event_loop_virtual_clock_enabled();
        if (now_ms) *now_ms = virtual_clock ? js_event_loop_virtual_clock_now_ms() : js_performance_monotonic_now_ms();
        return virtual_clock;
    }
    // A different active realm must not supply this document's clock.
    JsRuntimeState* state = js_runtime_state_for(runtime_get_eval_context(runtime));
    bool virtual_clock = state && state->event_loop && state->event_loop->virtual_clock_enabled;
    if (now_ms) {
        if (state && state->performance.frame_clock_active) *now_ms = state->performance.frame_clock_ms;
        else if (virtual_clock) *now_ms = state->event_loop->virtual_clock_ms;
        else *now_ms = (double)uv_hrtime() / 1e6;
    }
    return virtual_clock;
}

static const RadiantDocumentClockOps lambda_radiant_document_clock_ops = {
    lambda_radiant_document_clock,
};

static const RadiantScrollObserverOps lambda_radiant_scroll_observer_ops = {
    dom_notify_scroll_position_change,
};

static void* lambda_radiant_capture_iframe_context(DomDocument* parent) {
    Runtime* runtime = dom_document_script_runtime(parent);
    return runtime ? runtime_get_eval_context(runtime) : nullptr;
}

static void lambda_radiant_restore_iframe_context(UiContext* ui, DomDocument* parent, void* context) {
    EvalContext* owner = (EvalContext*)context;
    if (owner && (!radiant_eval_context_switch(owner) || !radiant_bind_document_script_host(ui, parent)))
        log_error("iframe context: could not restore the embedding document evaluator");
}

static bool lambda_radiant_defer_iframe_load() {
    EvalContext* active = (EvalContext*)eval_context_tls_runtime();
    return active && active->execution_depth != 0;
}

static void lambda_radiant_iframe_load_complete(DomDocument* parent, DomElement* frame) {
    if (!dom_document_has_js_realm(parent)) return;
    EvalContext* owner = runtime_get_eval_context(parent->js.runtime);
    if (owner && radiant_eval_context_switch(owner) && js_runtime_state_init(owner)) {
        dom_set_document(parent);
        dom_iframe_navigation_complete(frame);
    }
}

static bool lambda_radiant_export_runtime_acquire(void** owner) {
    if (!owner) return false;
    *owner = nullptr;
    Runtime* caller = context ? context->runtime : nullptr;
    if (!caller) return true;
    if (!runtime_borrow_acquire(caller)) return false;
    *owner = caller;
    return true;
}

static bool lambda_radiant_export_runtime_release(void* owner) {
    Runtime* runtime = (Runtime*)owner;
    EvalContext* borrower = runtime_get_eval_context(runtime);
    return borrower && radiant_eval_context_switch(borrower) && runtime_borrow_release(runtime);
}

static bool lambda_radiant_export_runtime_retirement_blocked() {
    return activation_current() || (context && context->execution_depth);
}

static const RadiantExportRuntimeHostOps lambda_radiant_export_runtime_host_ops = {
    lambda_radiant_export_runtime_acquire,
    lambda_radiant_export_runtime_release,
    lambda_radiant_export_runtime_retirement_blocked,
    lambda_radiant_load_export_transform,
};

static const RadiantEventSimScriptHostOps lambda_radiant_event_sim_script_host_ops = {
    lambda_event_sim_evaluate, lambda_event_sim_collect_gc,
    lambda_event_sim_animation_frame, lambda_event_sim_measure_frames,
    lambda_event_sim_clock_ms, lambda_event_sim_dialog_response, lambda_event_sim_selector_matcher,
    lambda_event_sim_element_from_point,
};

static const RadiantSpeechEventHostOps lambda_radiant_speech_event_host_ops = {
    lambda_radiant_speech_event,
};

static const Scene3dPhysicsEventHostOps lambda_scene3d_physics_event_host_ops = {
    lambda_scene3d_physics_event,
};

static const Scene3dNavigationEventHostOps lambda_scene3d_navigation_event_host_ops = {
    lambda_scene3d_navigation_event,
};

static const RadiantPdfExportHostOps lambda_radiant_pdf_export_host_ops = {
    lambda_radiant_export_pdf,
};

static const RadiantPackageLayoutHostOps lambda_radiant_package_layout_host_ops = {
    lambda_radiant_package_layout_callback,
};

static float lambda_radiant_geometry_fallback_dimension(DomElement* element, bool width_axis) {
    return dom_svg_geometry_fallback_dimension(element, width_axis);
}

static bool lambda_radiant_stack_has_space(size_t bytes) {
    uintptr_t limit = lambda_stack_recoverable_limit();
    uintptr_t position = lambda_stack_pointer();
    return position > limit && position - limit >= bytes;
}

static const RadiantLayoutHostOps lambda_radiant_layout_host_ops = {
    ScriptRunnerHostLayoutScope::suspend_watchdog_for_layout,
    script_runner_resume_js_watchdog,
    dom_observers_post_layout,
    lambda_radiant_capture_iframe_context,
    lambda_radiant_restore_iframe_context,
    lambda_radiant_defer_iframe_load,
    lambda_radiant_iframe_load_complete,
    lambda_radiant_geometry_fallback_dimension,
    lambda_radiant_stack_has_space,
};

static const RadiantResourceObserverOps lambda_radiant_resource_observer_ops = {
    dom_queue_resource_completion,
};

static bool lambda_radiant_focusable(DomNode* view, bool programmatic) {
    return programmatic ? is_view_programmatically_focusable(view) : is_view_focusable(view);
}

static bool lambda_radiant_allow_frame_reflow() {
    return !context || context->execution_depth == 0;
}

static const RadiantEventHostOps lambda_radiant_event_host_ops = {
    handle_event, lambda_radiant_focusable, radiant_sync_pseudo_state, radiant_sync_focus_style,
    lambda_event_dispatch_composition, radiant_editing_focused_caret_rect,
    radiant_run_behavior_init, radiant_run_autofocus, radiant_dispatch_window_event,
    radiant_dispatch_lambda_body_load, radiant_queue_content_visibility_event,
    radiant_dispatch_css_event, radiant_dispatch_svg_time_event,
    radiant_dispatch_scene_animation_event, radiant_dispatch_scene_state_event,
    lambda_radiant_allow_frame_reflow, dom_engine_frame_tick, radiant_document_has_pending_frames,
    radiant_focus_element, radiant_collect_stranded_dom, radiant_editing_animation_active,
    radiant_editing_animation_tick, radiant_set_input_capabilities, radiant_change_document_focus,
};

static const RadiantEventNavigationHostOps lambda_radiant_event_navigation_host_ops = {
    radiant_commit_navigation_requests, radiant_poll_async_document_loads,
    radiant_drain_async_document_loads, radiant_async_document_loads_pending,
    radiant_commit_async_document_loads, radiant_cancel_async_document_loads,
    radiant_execute_location_navigation, radiant_schedule_async_iframe_load,
};

static void* lambda_radiant_match_rebuilt_popover(void* node, void* old_root, void* new_root) {
    return view_state_corresponding_node((DomNode*)node, (DomNode*)old_root, (DomNode*)new_root, true);
}

static void lambda_radiant_follow_rebuild(DomDocument* document, DomNode* old_root, DomNode* new_root) {
    // a rebuild can rebind many weak targets. Share the document's ownership
    // walk until registration or retirement invalidates it (D5.5.1).
    DomNodeValidationScope owners(document);
    // Rebind event-owned references in the same order as the native rebuild used.
    radiant_frame_requests_follow_rebuild(document, old_root, new_root);
    radiant_pointer_capture_follow_rebuild(document, old_root, new_root);
    radiant_focus_events_follow_rebuild(document, old_root, new_root);
    radiant_navigation_requests_follow_rebuild(document, old_root, new_root);
    radiant_host_api->dom_catalog->popover_follow_rebuild(
        document, old_root, new_root, lambda_radiant_match_rebuilt_popover);
}

static const RadiantEventReconcileHostOps lambda_radiant_event_reconcile_host_ops = {
    radiant_apply_load_mutation_cascade, radiant_prepare_dom_mutation_layout,
    radiant_reconcile_pending_templates, radiant_reconcile_dom_mutations,
    radiant_notify_template_attribute, radiant_queue_template_render_events,
    lambda_radiant_follow_rebuild,
};

static const RadiantEventSimControllerHostOps lambda_radiant_event_sim_controller_ops = {
    radiant_dispatch_event_sim_pointer, radiant_dispatch_event_sim_touch,
    radiant_dispatch_event_sim_select_change, radiant_dispatch_editing_text_drag_drop,
};

bool radiant_register_dom_engine_providers() {
    if (!radiant_event_host_register(&lambda_radiant_event_host_ops) ||
        !radiant_event_navigation_host_register(&lambda_radiant_event_navigation_host_ops) ||
        !radiant_event_reconcile_host_register(&lambda_radiant_event_reconcile_host_ops) ||
        !radiant_event_sim_controller_host_register(&lambda_radiant_event_sim_controller_ops) ||
        !lambda_document_host_register(&radiant_document_host_operations) ||
        !radiant_document_clock_register(&lambda_radiant_document_clock_ops) ||
        !radiant_scroll_observer_register(&lambda_radiant_scroll_observer_ops) ||
        !radiant_layout_host_register(&lambda_radiant_layout_host_ops) ||
        !radiant_package_layout_host_register(&lambda_radiant_package_layout_host_ops) ||
        !radiant_pdf_export_host_register(&lambda_radiant_pdf_export_host_ops) ||
        !radiant_speech_event_host_register(&lambda_radiant_speech_event_host_ops) ||
        !scene3d_physics_event_host_register(&lambda_scene3d_physics_event_host_ops) ||
        !scene3d_navigation_event_host_register(&lambda_scene3d_navigation_event_host_ops) ||
        !radiant_export_runtime_host_register(&lambda_radiant_export_runtime_host_ops) ||
        !radiant_event_sim_script_host_register(&lambda_radiant_event_sim_script_host_ops) ||
        !lambda_source_position_host_register() ||
        !lambda_radiant_devtools_host_register() ||
        !lambda_state_store_host_register() ||
        !lambda_editing_dom_host_register() ||
        !lambda_script_loop_host_register() ||
        !lambda_loader_runtime_host_register() ||
        !lambda_reactive_render_host_register() ||
        !radiant_resource_observer_register(&lambda_radiant_resource_observer_ops) ||
        !dom_canvas_register_engine(&radiant_canvas_operations) ||
        !dom_webgl_register_engine(&radiant_webgl_operations) ||
        !dom_style_register_engine(&radiant_style_operations) ||
        !dom_host_register_engine(&radiant_host_operations) ||
        !dom_collection_register_types(&radiant_collection_types) ||
        !dom_event_register_host(&radiant_event_host_operations)) {
        log_error("[DOM_ENGINE_INIT] registration rejected a conflicting native provider");
        return false;
    }
    // Installing Lambda after a native UI must still attach the event hooks.
    if (!radiant_register_event_hooks()) return false;
    return true;
}

RADIANT_C_API void radiant_jube_register_static(void) {
    if (!radiant_register_dom_engine_providers()) return;
    dom_webgl_register_static();
    radiant_animation_register_static();
    jube_register_static_module(&radiant_module);
}

// The engine half of the DOM_F_ENGINE catalog rows (F32). Each forwards to the
// same body `radiant.*` publishes, so `dom.get_state` and `radiant.get_state`
// are one implementation -- which is what lets the behaviour package migrate to
// `dom.*` without behaviour changing under it (ES44).
//
// dispatch is wired to radiant's event-name form; the catalog row types its
// second argument as an event object, and reconciling those two spellings is
// part of the package migration rather than of this wiring.
#define RADIANT_PROVIDE_ENGINE_0(name, fn) \
    extern "C" Item dom_engine_##name(void) { return fn(); }
#define RADIANT_PROVIDE_ENGINE_4(name, fn) \
    extern "C" Item dom_engine_##name(Item a, Item b, Item c, Item d) { return fn(a, b, c, d); }
#define RADIANT_PROVIDE_ENGINE_5(name, fn) \
    extern "C" Item dom_engine_##name(Item a, Item b, Item c, Item d, Item e) { \
        return fn(a, b, c, d, e); }
#define RADIANT_PROVIDE_ENGINE_1(name, fn) \
    extern "C" Item dom_engine_##name(Item a) { return fn(a); }
#define RADIANT_PROVIDE_ENGINE_2(name, fn) \
    extern "C" Item dom_engine_##name(Item a, Item b) { return fn(a, b); }
#define RADIANT_PROVIDE_ENGINE_3(name, fn) \
    extern "C" Item dom_engine_##name(Item a, Item b, Item c) { return fn(a, b, c); }

RADIANT_PROVIDE_ENGINE_2(get_state, fn_radiant_get_state)
RADIANT_PROVIDE_ENGINE_3(set_state, fn_radiant_set_state)
RADIANT_PROVIDE_ENGINE_1(request_change, fn_radiant_request_change)
RADIANT_PROVIDE_ENGINE_1(focused, fn_radiant_focused)
RADIANT_PROVIDE_ENGINE_2(focus_set, fn_radiant_focus_set)
RADIANT_PROVIDE_ENGINE_1(mouse_focus, fn_radiant_mouse_focus)
RADIANT_PROVIDE_ENGINE_1(activate_popover, fn_radiant_activate_popover)
RADIANT_PROVIDE_ENGINE_1(keyboard_click, fn_radiant_keyboard_click)
RADIANT_PROVIDE_ENGINE_1(forward_label_click, fn_radiant_forward_label_click)
RADIANT_PROVIDE_ENGINE_2(keyboard_command, fn_radiant_keyboard_command)
RADIANT_PROVIDE_ENGINE_3(caret_operation, fn_radiant_caret_operation)
RADIANT_PROVIDE_ENGINE_2(pointer_selection, fn_radiant_pointer_selection)
RADIANT_PROVIDE_ENGINE_4(compose, fn_radiant_compose)
RADIANT_PROVIDE_ENGINE_1(ime_status, fn_radiant_ime_status)
RADIANT_PROVIDE_ENGINE_2(edit_sync_selection, fn_radiant_edit_sync_selection)
RADIANT_PROVIDE_ENGINE_1(ime_session, fn_radiant_ime_session)
RADIANT_PROVIDE_ENGINE_2(set_ime_session, fn_radiant_set_ime_session)
RADIANT_PROVIDE_ENGINE_3(ime_popup, fn_radiant_ime_popup)
RADIANT_PROVIDE_ENGINE_2(set_chinese_ime, fn_radiant_set_chinese_ime)
RADIANT_PROVIDE_ENGINE_1(clear_ime_preedit, fn_radiant_clear_ime_preedit)
RADIANT_PROVIDE_ENGINE_0(clipboard_text, fn_radiant_clipboard_text)
RADIANT_PROVIDE_ENGINE_0(clipboard_read, fn_radiant_clipboard_read)
RADIANT_PROVIDE_ENGINE_1(clipboard_write, fn_radiant_clipboard_write)
RADIANT_PROVIDE_ENGINE_2(edit_selection_text, fn_radiant_dom_edit_selection_text)
RADIANT_PROVIDE_ENGINE_2(edit_selection_html, fn_radiant_dom_edit_selection_html)
RADIANT_PROVIDE_ENGINE_4(edit_clipboard_write, fn_radiant_dom_edit_clipboard_write)
RADIANT_PROVIDE_ENGINE_1(context_menu_target, fn_radiant_context_menu_target)
RADIANT_PROVIDE_ENGINE_3(edit_insert_at_boundary, fn_radiant_dom_insert_at_boundary)
RADIANT_PROVIDE_ENGINE_2(edit_insert_break, fn_radiant_dom_insert_line_break)
RADIANT_PROVIDE_ENGINE_2(edit_select_host, fn_radiant_dom_select_edit_host)
RADIANT_PROVIDE_ENGINE_4(edit_replace_range, fn_radiant_replace_range)
RADIANT_PROVIDE_ENGINE_4(edit_split_block, fn_radiant_dom_insert_paragraph)
RADIANT_PROVIDE_ENGINE_2(key_intent, fn_radiant_key_intent)
RADIANT_PROVIDE_ENGINE_3(navigation_destination, fn_radiant_navigation_destination)
RADIANT_PROVIDE_ENGINE_2(open_context_menu, fn_radiant_open_context_menu)
RADIANT_PROVIDE_ENGINE_1(request_navigation, fn_radiant_request_navigation)
RADIANT_PROVIDE_ENGINE_3(set_caret, fn_radiant_dom_set_caret)
RADIANT_PROVIDE_ENGINE_3(set_ime_preedit, fn_radiant_set_ime_preedit)
RADIANT_PROVIDE_ENGINE_3(set_password_reveal, fn_radiant_set_password_reveal)
RADIANT_PROVIDE_ENGINE_1(tc_value, fn_radiant_text_control)
RADIANT_PROVIDE_ENGINE_1(ime_preedit, fn_radiant_ime_preedit)
RADIANT_PROVIDE_ENGINE_1(tc_selection_start, fn_radiant_selection_start)
RADIANT_PROVIDE_ENGINE_1(tc_selection_end, fn_radiant_selection_end)
RADIANT_PROVIDE_ENGINE_2(edit_node, fn_radiant_dom_edit_node)
RADIANT_PROVIDE_ENGINE_2(edit_start, fn_radiant_dom_edit_start)
RADIANT_PROVIDE_ENGINE_2(edit_end, fn_radiant_dom_edit_end)
RADIANT_PROVIDE_ENGINE_2(edit_start_container, fn_radiant_dom_edit_start_container)
RADIANT_PROVIDE_ENGINE_2(edit_end_container, fn_radiant_dom_edit_end_container)
RADIANT_PROVIDE_ENGINE_2(edit_epoch, fn_radiant_dom_edit_epoch)
RADIANT_PROVIDE_ENGINE_2(edit_begin_transaction, fn_radiant_dom_edit_begin_transaction)
RADIANT_PROVIDE_ENGINE_2(edit_abort_transaction, fn_radiant_dom_edit_abort_transaction)
RADIANT_PROVIDE_ENGINE_2(edit_retain_delta, fn_radiant_dom_edit_retain_delta)
RADIANT_PROVIDE_ENGINE_4(edit_replay_delta, fn_radiant_dom_edit_replay_delta)
RADIANT_PROVIDE_ENGINE_2(edit_release_delta, fn_radiant_dom_edit_release_delta)
RADIANT_PROVIDE_ENGINE_1(edit_session, fn_radiant_dom_edit_session)
RADIANT_PROVIDE_ENGINE_2(set_edit_session, fn_radiant_dom_set_edit_session)
RADIANT_PROVIDE_ENGINE_2(bind_model_edit_surface, fn_radiant_bind_model_edit_surface)
RADIANT_PROVIDE_ENGINE_2(finish_model_edit, fn_radiant_finish_model_edit)
RADIANT_PROVIDE_ENGINE_3(source_drag_position, fn_radiant_source_drag_position)
RADIANT_PROVIDE_ENGINE_2(set_close_guard, fn_radiant_set_close_guard)
RADIANT_PROVIDE_ENGINE_1(request_window_close, fn_radiant_request_window_close)
RADIANT_PROVIDE_ENGINE_2(set_window_title, fn_radiant_set_window_title)
RADIANT_PROVIDE_ENGINE_2(set_window_min_width, fn_radiant_set_window_min_width)

// is_focusable has no radiant.* spelling to forward to: the engine keeps the
// predicate internal and publishes only focus_candidates, the whole list. A
// caller asking about one element should not have to collect every focusable
// element and search it, so the seam exposes the predicate itself. A DomElement
// is a View in this engine, which is why the cast is a cast and not a lookup.
extern bool is_view_focusable(View* view);

extern "C" Item dom_engine_is_focusable(Item node_item) {
    DomElement* elem = radiant_dom_element_from_item(node_item, "IS_FOCUSABLE");
    return radiant_bool_item(elem && is_view_programmatically_focusable((View*)elem));
}

// The flag-carrying dispatch seam (F32). radiant.dispatch keeps its name-only
// signature; the catalog's row is the one that takes an event.
extern "C" bool radiant_dispatch_event_with_flags_from_script(void* dom_node,
                                                              const char* event_name,
                                                              bool bubbles, bool cancelable);

extern "C" Item dom_engine_dispatch_event(Item node_item, Item type_item,
                                          Item bubbles_item, Item cancelable_item) {
    // nested dispatch allocates before copying its name; retain the GC string (D6.3.3).
    RootFrame roots(2);
    Rooted<Item> node_root(roots, node_item);
    Rooted<Item> type_root(roots, type_item);
    DomElement* elem = radiant_dom_element_from_item(node_root.get(), "DISPATCH_EVENT");
    const char* type = fn_to_cstr(type_root.get());
    if (!elem || !type || !type[0]) return radiant_bool_item(false);
    return radiant_bool_item(radiant_dispatch_event_with_flags_from_script(
        (void*)elem, type, is_truthy(bubbles_item), is_truthy(cancelable_item)));
}

// F32/ES45: the rest of the engine's DOM surface, so `dom.*` can be the sole
// API and radiant.* can keep only what is not DOM at all.
RADIANT_PROVIDE_ENGINE_1(caret_surface, fn_radiant_caret_surface)
RADIANT_PROVIDE_ENGINE_1(focus_candidates, fn_radiant_focus_candidates)
RADIANT_PROVIDE_ENGINE_1(check_validity, fn_radiant_check_validity)
RADIANT_PROVIDE_ENGINE_1(close_context_menu, fn_radiant_close_context_menu)
RADIANT_PROVIDE_ENGINE_1(custom_validity, fn_radiant_custom_validity)
RADIANT_PROVIDE_ENGINE_2(dom_delete_dom_range, fn_radiant_dom_delete_dom_range)
RADIANT_PROVIDE_ENGINE_2(dom_edit_text, fn_radiant_dom_edit_text)
RADIANT_PROVIDE_ENGINE_4(dom_merge_adjacent_blocks, fn_radiant_dom_merge_adjacent_blocks)
RADIANT_PROVIDE_ENGINE_3(dom_insert_html, fn_radiant_dom_insert_html)
RADIANT_PROVIDE_ENGINE_3(dom_replace_dom_range, fn_radiant_dom_replace_dom_range)
RADIANT_PROVIDE_ENGINE_5(dom_replace_range, fn_radiant_dom_replace_range)
RADIANT_PROVIDE_ENGINE_5(dom_unwrap_range, fn_radiant_dom_unwrap_range)
RADIANT_PROVIDE_ENGINE_5(dom_wrap_range, fn_radiant_dom_wrap_range)
RADIANT_PROVIDE_ENGINE_1(dropdown_open, fn_radiant_dropdown_open)
RADIANT_PROVIDE_ENGINE_1(embedded_document_root, fn_radiant_embedded_document_root)
RADIANT_PROVIDE_ENGINE_1(embedding_element, fn_radiant_embedding_element)
RADIANT_PROVIDE_ENGINE_0(form_boundary, fn_radiant_form_boundary)
RADIANT_PROVIDE_ENGINE_2(form_entries, fn_radiant_form_entries)
RADIANT_PROVIDE_ENGINE_1(form_url, fn_radiant_form_url)
RADIANT_PROVIDE_ENGINE_1(hover_index, fn_radiant_hover_index)
RADIANT_PROVIDE_ENGINE_1(option_count, fn_radiant_option_count)
RADIANT_PROVIDE_ENGINE_1(capture_pointer, fn_radiant_capture_pointer)
RADIANT_PROVIDE_ENGINE_2(set_canvas_pixels, fn_radiant_set_canvas_pixels)
RADIANT_PROVIDE_ENGINE_3(set_canvas_pixels_rect, fn_radiant_set_canvas_pixels_rect)
RADIANT_PROVIDE_ENGINE_2(audio_open, fn_radiant_audio_open)
RADIANT_PROVIDE_ENGINE_2(audio_capture, fn_radiant_audio_capture)
RADIANT_PROVIDE_ENGINE_3(audio_play, fn_radiant_audio_play)
RADIANT_PROVIDE_ENGINE_3(midi_open, fn_radiant_midi_open)
RADIANT_PROVIDE_ENGINE_4(midi_command, fn_radiant_midi_command)
RADIANT_PROVIDE_ENGINE_2(midi_info, fn_radiant_midi_info)
RADIANT_PROVIDE_ENGINE_0(speech_voices, fn_radiant_speech_voices)
RADIANT_PROVIDE_ENGINE_3(speak, fn_radiant_speak)
RADIANT_PROVIDE_ENGINE_3(speech_command, fn_radiant_speech_command)
RADIANT_PROVIDE_ENGINE_2(speech_info, fn_radiant_speech_info)
RADIANT_PROVIDE_ENGINE_1(audio_clock, fn_radiant_audio_clock)
RADIANT_PROVIDE_ENGINE_2(audio_pause, fn_radiant_audio_pause)
RADIANT_PROVIDE_ENGINE_2(audio_close, fn_radiant_audio_close)
RADIANT_PROVIDE_ENGINE_2(audio_state, fn_radiant_audio_state)
RADIANT_PROVIDE_ENGINE_2(set_relative_mouse, fn_radiant_set_relative_mouse)
RADIANT_PROVIDE_ENGINE_1(relative_mouse_active, fn_radiant_relative_mouse_active)
RADIANT_PROVIDE_ENGINE_2(set_window_fullscreen, fn_radiant_set_window_fullscreen)
RADIANT_PROVIDE_ENGINE_1(window_fullscreen, fn_radiant_window_fullscreen)
RADIANT_PROVIDE_ENGINE_1(window_fullscreen_enabled, fn_radiant_window_fullscreen_enabled)
RADIANT_PROVIDE_ENGINE_1(query_local_fonts, fn_radiant_query_local_fonts)
RADIANT_PROVIDE_ENGINE_2(input_operation, fn_radiant_input_operation)
RADIANT_PROVIDE_ENGINE_3(set_range_from_point, fn_radiant_set_range_from_point)
RADIANT_PROVIDE_ENGINE_1(range_max, fn_radiant_range_max)
RADIANT_PROVIDE_ENGINE_1(range_min, fn_radiant_range_min)
RADIANT_PROVIDE_ENGINE_1(range_value, fn_radiant_range_value)
RADIANT_PROVIDE_ENGINE_1(reset_form, fn_radiant_reset_form)
RADIANT_PROVIDE_ENGINE_2(scroll_operation, fn_radiant_scroll_operation)
RADIANT_PROVIDE_ENGINE_1(selected_index, fn_radiant_selected_index)
RADIANT_PROVIDE_ENGINE_2(set_dropdown_open, fn_radiant_set_dropdown_open)
RADIANT_PROVIDE_ENGINE_2(set_hover_index, fn_radiant_set_hover_index)
RADIANT_PROVIDE_ENGINE_2(set_selected_index, fn_radiant_set_selected_index)
RADIANT_PROVIDE_ENGINE_2(submit_event, fn_radiant_submit_event)
RADIANT_PROVIDE_ENGINE_1(value_at_focus, fn_radiant_value_at_focus)

// ---------------------------------------------------------------------------
// The strong half of the seams declared in lambda/dom/dom_engine.h.
//
// These live here, not in a file of their own, for a link reason worth stating:
// a static archive contributes an object only to resolve an undefined symbol,
// and a weak definition already resolves one. A provider object that nothing
// else references is therefore never pulled in, and the core's weak defaults
// win silently -- which is exactly what happened when these were their own
// translation unit: form input and history went quiet with a clean build. This
// object is pulled in for the module registration, so its strong definitions
// are present at the final link.
// ---------------------------------------------------------------------------
#include "../../dom/dom_engine.h"
#include "radiant_input_value.hpp"

extern "C" bool radiant_author_template_event_live(const char* event_name);
extern "C" void radiant_dispatch_author_template_participant(void* dom_node, Item event,
                                                             const char* event_name);
extern "C" void radiant_dom_reset_wrapper_cache_current_heap(void);
struct RadiantHistoryTraversal;
extern "C" bool radiant_history_initialize(DomDocument* document);
extern "C" int radiant_history_length(DomDocument* document);
extern "C" const char* radiant_history_scroll_restoration(DomDocument* document);
extern "C" bool radiant_history_go(DomDocument* document, int delta, RadiantHistoryTraversal* t);
extern "C" bool radiant_history_set_location(DomDocument* document, const char* url_text,
                                             RadiantHistoryTraversal* t);
#define PROVIDE(ret, name, params, args) \
    extern "C" ret dom_engine_##name params { return radiant_##name args; }
#define PROVIDE_VOID(name, params, args) \
    extern "C" void dom_engine_##name params { radiant_##name args; }

extern "C" bool dom_engine_author_template_event_live(const char* n) {
    return radiant_author_template_event_live(n);
}
extern "C" void dom_engine_dispatch_author_template_participant(void* d, Item e, const char* n) {
    radiant_dispatch_author_template_participant(d, e, n);
}
extern "C" DocState* dom_engine_document_ensure_state(DomDocument* d, const char* o) {
    return radiant_document_ensure_state(d, o);
}
extern "C" void dom_engine_reset_wrapper_cache(void) { radiant_dom_reset_wrapper_cache_current_heap(); }
extern "C" bool dom_engine_exec_command(void* d, const char* c, const char* v) {
    return radiant_dom_exec_command(d, c, v);
}
extern "C" void* dom_engine_element_from_point(DomDocument* d, float x, float y) {
    return radiant_document_element_from_point(d, x, y);
}
extern "C" void* dom_engine_subtree_element_from_point(DomElement* root, float x, float y) {
    return radiant_subtree_element_from_point(root, x, y);
}
extern "C" bool dom_engine_hit_test_skips_subtree(DomElement* element) {
    return view_backface_is_hidden(element, BACKFACE_HIT_TEST) ||
        view_content_visibility_hides(element, CONTENT_VISIBILITY_PAINT);
}
extern "C" bool dom_engine_content_hidden_for_user_agent(DomElement* element) {
    return view_content_visibility_hides(element, CONTENT_VISIBILITY_USER_AGENT);
}
extern "C" bool dom_engine_content_is_skipped(DomElement* element, bool include_self) {
    return view_content_visibility_hides(element, CONTENT_VISIBILITY_PAINT, include_self);
}
extern "C" char* dom_engine_element_inner_text(DomElement* element) {
    if (!element) return nullptr;
    if (view_content_visibility_hides(element, CONTENT_VISIBILITY_PAINT, true))
        return mem_dup_n("", 0, MEM_CAT_DOM);
    if (element->view_type == RDT_VIEW_NONE || element->display.outer == CSS_VALUE_NONE)
        return nullptr;
    DomRange range = {};
    range.start = {element, 0};
    range.end = {element, dom_node_boundary_length(element)};
    return dom_range_to_string_ex(&range, DOM_STRINGIFY_INNER_TEXT);
}

PROVIDE(bool, history_initialize, (DomDocument* d), (d))
PROVIDE(int, history_length, (DomDocument* d), (d))
PROVIDE(const char*, history_scroll_restoration, (DomDocument* d), (d))
PROVIDE(bool, history_go, (DomDocument* d, int delta, RadiantHistoryTraversal* t), (d, delta, t))
PROVIDE(bool, history_set_location,
        (DomDocument* d, const char* u, RadiantHistoryTraversal* t), (d, u, t))

extern "C" int dom_engine_input_value_kind(const char* type) {
    return (int)radiant_input_value_kind(type);
}
PROVIDE(const char*, input_live_value, (DomElement* e), (e))
PROVIDE(bool, input_set_live_value, (DomElement* e, const char* v), (e, v))
PROVIDE_VOID(input_reset_live_value, (DomElement* e), (e))
PROVIDE(bool, input_value_sanitize,
        (const char* t, const char* v, char* out, size_t n), (t, v, out, n))
PROVIDE(bool, input_value_as_number,
        (const char* t, const char* v, double* out), (t, v, out))
PROVIDE_VOID(input_value_validate,
        (const char* t, const char* v, const char* mn, const char* mx, const char* st,
         RadiantInputValidity* out), (t, v, mn, mx, st, out))

PROVIDE_VOID(reconcile_dom_mutations, (UiContext* u, DomDocument* d), (u, d))

extern "C" void dom_engine_sync_pseudo_state(void* view, uint32_t flag, bool set) {
    radiant_sync_pseudo_state((View*)view, flag, set);
}
