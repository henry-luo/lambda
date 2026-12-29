#include "js_runtime_internal.hpp"
#include "js_host_globals.hpp"
#include "js_host_hooks.h"
#include "js_object_meta.h"
#include "js_state_guards.h"
#include "lambda/core/js_well_known_names.h"
#include "../runtime/lambda-root-frame.hpp"
#include "js_realm.hpp"
#include "lib/mem_grow.hpp"
#include "../module/node_core/node_url.hpp"
#include "../jube/jube_registry.h"
#include "lib/url.h"
#include "lib/escape.h"

// =============================================================================
// URL Constructor — wraps lib/url.c
// =============================================================================


extern "C" Item js_global_url_search_params_new(Item init) {
    if (!jube_activate_node_shared_primitives()) {
        log_error("js_global_url_search_params_new: shared URL primitive initialization failed");
        return ItemNull;
    }
    return js_url_search_params_new(init);
}

static char* js_url_string_to_cstr(String* s) {
    if (!s) return NULL;
    size_t cap = (size_t)s->len * 3 + 1;
    char* out = (char*)mem_alloc(cap, MEM_CAT_JS_RUNTIME);
    if (!out) return NULL;
    size_t pos = 0;
    for (int i = 0; i < (int)s->len; i++) {
        unsigned char ch = (unsigned char)s->chars[i];
        if (ch == '\0') {
            out[pos++] = '%';
            out[pos++] = '0';
            out[pos++] = '0';
        } else {
            out[pos++] = (char)ch;
        }
    }
    out[pos] = '\0';
    return out;
}

struct JsUrlField {
    const char* name;
    const char* (*get)(const Url*);
    bool readonly;
};
static const JsUrlField js_url_fields[] = {
    {"href", url_get_href, false}, {"origin", url_get_origin, true},
    {"protocol", url_get_protocol, false}, {"username", url_get_username, false},
    {"password", url_get_password, false}, {"host", url_get_host, false},
    {"hostname", url_get_hostname, false}, {"port", url_get_port, false},
    {"pathname", url_get_pathname, false}, {"search", url_get_search, false},
    {"hash", url_get_hash, false}, {"searchParams", nullptr, true}
};
static constexpr int js_url_field_count = sizeof(js_url_fields) / sizeof(js_url_fields[0]);

static Item js_url_record(Item receiver) {
    return js_native_private_array_state(receiver, JS_CLASS_URL,
        js_url_field_count, "Illegal URL receiver");
}

Item js_url_get_component(Item receiver, const char* name) {
    JS_ASSIGN_OR_RETURN(record, js_url_record(receiver));
    for (int index = 0; index < js_url_field_count; index++) {
        if (!strcmp(name, js_url_fields[index].name)) return js_elements_get_int(record, index);
    }
    return make_js_undefined();
}

static Item js_url_field_get(Item callee, Item receiver, Item*, int, uint64_t*) {
    size_t index = js_fn_native((JsFunction*)callee.function)->target.bits;
    JS_ASSIGN_OR_RETURN(record, js_url_record(receiver));
    return js_elements_get_int(record, index);
}

static constexpr size_t JS_URL_PATHNAME_INDEX = 8;
static constexpr size_t JS_URL_SEARCH_INDEX = 9;
static constexpr size_t JS_URL_PARAMS_INDEX = js_url_field_count - 1;
static Item js_url_record_from_native(const Url* url, Item params);

static Item js_url_replace_component(Item receiver, size_t index, Item input, bool refresh_params) {
    RootFrame roots(6);
    Rooted<Item> owner(roots, receiver), text(roots, input);
    Rooted<Item> record(roots, js_url_record(owner.get())), replacement(roots, ItemNull);
    Rooted<Item> params(roots, ItemNull), key(roots, ItemNull);
    JS_RETURN_IF_ERROR(record.get());
    params.set(js_elements_get_int(record.get(), JS_URL_PARAMS_INDEX));
    char* value = js_url_string_to_cstr(it2s(text.get()));
    if (!value) return ItemError;
    Url* parsed = nullptr;
    if (index == 0) parsed = url_parse(value);
    else {
        parsed = url_parse(it2s(js_elements_get_int(record.get(), 0))->chars);
        if (parsed && index == JS_URL_PATHNAME_INDEX) {
            if (url_set_pathname(parsed, value) != URL_OK) {
                url_destroy(parsed); mem_free(value); return ItemError;
            }
        } else if (parsed) {
            const char* query = value[0] == '?' ? value + 1 : value;
            uint8_t keep[256];
            // the URL query set preserves escapes, while form serialization comes from URLSearchParams.
            for (size_t ch = 0; ch < sizeof(keep); ++ch)
                keep[ch] = ch > 0x20 && ch < 0x7f && ch != '"' && ch != '#' && ch != '<' && ch != '>' &&
                    !(ch == '\'' && url_scheme_is_special(parsed->scheme));
            char* encoded = url_encode_with_table(query, strlen(query), keep);
            StrBuf* search = strbuf_new();
            if (!encoded || !search) {
                if (encoded) mem_free(encoded);
                if (search) strbuf_free(search);
                url_destroy(parsed); mem_free(value); return ItemError;
            }
            if (value[0]) strbuf_append_char(search, '?');
            strbuf_append_str(search, encoded);
            mem_free(encoded);
            UrlError status = url_set_search(parsed, search->str);
            strbuf_free(search);
            String* href = status == URL_OK ? url_construct_href(parsed) : nullptr;
            Url* updated = href ? url_parse(href->chars) : nullptr;
            if (href) mem_free(href);
            url_destroy(parsed);
            parsed = updated;
        }
    }
    mem_free(value);
    if (!parsed || !parsed->is_valid) {
        if (parsed) url_destroy(parsed);
        return js_throw_type_error("Invalid URL");
    }
    replacement.set(js_url_record_from_native(parsed, params.get()));
    if (item_is_error(replacement.get())) { url_destroy(parsed); return replacement.get(); }
    key.set({.item = s2it(mvp_lmd_internal_name(LMD_INTERNAL_URL))});
    Item result = js_private_property_set(owner.get(), key.get(), replacement.get(), 0);
    if (!item_is_error(result) && refresh_params) {
        const char* search = url_get_search(parsed);
        result = node_url_search_params_replace_query(params.get(), search ? search : "",
            search ? (int)strlen(search) : 0);
    }
    url_destroy(parsed);
    return item_is_error(result) ? result : make_js_undefined();
}

Item js_url_search_params_update(Item params_item) {
    RootFrame roots(4);
    Rooted<Item> params(roots, params_item), owner(roots, ItemNull), query(roots, ItemNull);
    Rooted<Item> key(roots, {.item = s2it(mvp_lmd_internal_name(LMD_INTERNAL_URL))});
    Item found = ItemNull;
    if (js_ordinary_get_own(params.get(), key.get(), params.get(), &found) != JS_OWN_READY)
        return make_js_undefined();
    owner.set(found);
    if (!js_object_has_class(owner.get(), JS_CLASS_URL)) return make_js_undefined();
    query.set(node_url_search_params_string(params.get()));
    JS_RETURN_IF_ERROR(query.get());
    return js_url_replace_component(owner.get(), JS_URL_SEARCH_INDEX, query.get(), false);
}

static Item js_url_field_set(Item callee, Item receiver, Item* args, int argc, uint64_t*) {
    size_t index = js_fn_native((JsFunction*)callee.function)->target.bits;
    RootFrame roots(3);
    Rooted<Item> owner(roots, receiver), record(roots, js_url_record(receiver));
    JS_RETURN_IF_ERROR(record.get());
    Rooted<Item> value(roots, js_to_string(argc ? args[0] : make_js_undefined()));
    JS_RETURN_IF_ERROR(value.get());
    if (index == 0 || index == JS_URL_SEARCH_INDEX || index == JS_URL_PATHNAME_INDEX)
        return js_url_replace_component(owner.get(), index, value.get(), index != JS_URL_PATHNAME_INDEX);
    JS_RETURN_IF_ERROR(js_elements_set_int(record.get(), index, value.get()));
    return make_js_undefined();
}

static Item js_url_to_string(void) {
    JS_ASSIGN_OR_RETURN(record, js_url_record(js_get_this()));
    return js_elements_get_int(record, 0);
}

Item js_install_url_constructor(Item global) {
    RootFrame roots(4);
    if (!roots.valid()) return ItemError;
    Rooted<Item> constructor(roots, js_install_native_constructor(global, "URL",
        js_url_construct_with_base));
    Rooted<Item> prototype(roots, js_get_key_cstr(constructor.get(), "prototype"));
    Rooted<Item> getter(roots, ItemNull), setter(roots, ItemNull);
    for (size_t index = 0; index < js_url_field_count; index++) {
        const JsUrlField* field = &js_url_fields[index];
        getter.set(js_new_native_payload_function(js_url_field_get, index, 0));
        setter.set(field->readonly ? ItemNull :
            js_new_native_payload_function(js_url_field_set, index, 1));
        js_install_native_accessor(prototype.get(), js_name_item(field->name),
            getter.get(), setter.get(), 0);
    }
    js_install_native_method(prototype.get(), "toString", js_url_to_string);
    js_install_native_method(prototype.get(), "toJSON", js_url_to_string);
    return constructor.get();
}

static Item js_url_record_from_native(const Url* url, Item existing_params) {
    RootFrame roots(3);
    Rooted<Item> record(roots, js_array_new(0)), params(roots, existing_params), value(roots, ItemNull);
    for (size_t index = 0; index < js_url_field_count; ++index) {
        const JsUrlField* field = &js_url_fields[index];
        const char* text = field->get ? field->get(url) : url_get_search(url);
        value.set(text ? js_name_item(text, strlen(text)) : ItemEmptyString);
        if (!field->get) {
            if (params.get().item == ITEM_NULL) params.set(js_url_search_params_new(value.get()));
            value.set(params.get());
        }
        JS_RETURN_IF_ERROR(value.get());
        JS_RETURN_IF_ERROR(js_array_push(record.get(), value.get()));
    }
    return record.get();
}

static Item js_url_to_object(Url* url) {
    if (!url || !url->is_valid) {
        if (url) url_destroy(url);
        return js_throw_type_error("Invalid URL");
    }
    if (!jube_activate_node_shared_primitives()) { url_destroy(url); return ItemError; }
    RootFrame roots(4);
    Rooted<Item> record(roots, js_url_record_from_native(url, ItemNull));
    url_destroy(url);
    JS_RETURN_IF_ERROR(record.get());
    Rooted<Item> key(roots, {.item = s2it(mvp_lmd_internal_name(LMD_INTERNAL_URL))});
    Rooted<Item> object(roots, js_native_private_array_object(JS_CLASS_URL, key.get(), record.get(), ItemNull));
    JS_RETURN_IF_ERROR(object.get());
    Rooted<Item> params(roots, js_elements_get_int(record.get(), JS_URL_PARAMS_INDEX));
    // the live parameter object retains its URL owner through an unforgeable, traced private edge.
    JS_RETURN_IF_ERROR(js_private_field_define(params.get(), key.get(), object.get()));
    return object.get();
}

extern "C" Item js_url_construct(Item input) {
    RootFrame roots(2);
    Rooted<Item> input_root(roots, input);
    Rooted<Item> input_text_root(roots, js_to_string(input_root.get()));
    if (item_is_error(input_text_root.get())) return input_text_root.get();
    String* s = it2s(input_text_root.get());
    if (!s || s->len == 0) return js_throw_type_error("Invalid URL");

    char* input_str = js_url_string_to_cstr(s);
    if (!input_str) return ItemError;
    Url* url = url_parse(input_str);
    mem_free(input_str);
    return js_url_to_object(url);
}

extern "C" Item js_url_construct_with_base(Item input, Item base) {
    TypeId tid_base = get_type_id(base);
    if (tid_base != LMD_TYPE_STRING) {
        if (tid_base == LMD_TYPE_UNDEFINED) {
            return js_url_construct(input);
        }
    }

    RootFrame roots(4);
    Rooted<Item> input_root(roots, input);
    Rooted<Item> base_root(roots, base);
    Rooted<Item> input_text_root(roots, js_to_string(input_root.get()));
    if (item_is_error(input_text_root.get())) return input_text_root.get();

    Rooted<Item> base_text_root(roots, js_to_string(base_root.get()));
    if (item_is_error(base_text_root.get())) return base_text_root.get();

    String* base_str = it2s(base_text_root.get());
    if (!base_str || base_str->len == 0) {
        return js_throw_type_error("Invalid URL");
    }

    String* s = it2s(input_text_root.get());
    if (!s) return ItemError;

    char* base_cstr = js_url_string_to_cstr(base_str);
    if (!base_cstr) return ItemError;
    Url* base_url = url_parse(base_cstr);
    mem_free(base_cstr);
    if (!base_url || !base_url->is_valid) {
        if (base_url) url_destroy(base_url);
        return js_throw_type_error("Invalid URL");
    }
    char* input_cstr = js_url_string_to_cstr(s);
    if (!input_cstr) {
        url_destroy(base_url);
        return ItemError;
    }
    Url* url = url_parse_with_base(input_cstr, base_url);
    mem_free(input_cstr);
    url_destroy(base_url);
    return js_url_to_object(url);
}
