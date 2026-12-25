#include "js_runtime_internal.hpp"
#include "lambda/core/js_well_known_names.h"
#include "../runtime/lambda-root-frame.hpp"
#include "js_intl_likely_subtags.h"
#include "js_intl_locale.h"
#include "js_object_meta.h"

// =============================================================================
// Intl namespace — compact English-locale support plus Intl.Segmenter.
//
// The runtime ships no CLDR/ICU database, so its locale data currently has one
// canonical entry (`en`). NumberFormat and Collator still expose the useful
// default formatting and natural-order comparison surface. Segmenter remains
// the editor's ASCII-oriented word helper.
// =============================================================================
static bool js_intl_number_format_is_available_locale(Item locale) {
    if (get_type_id(locale) != LMD_TYPE_STRING) return false;
    String* value = it2s(locale);
    return value && value->len == 2 &&
        (value->chars[0] == 'e' || value->chars[0] == 'E') &&
        (value->chars[1] == 'n' || value->chars[1] == 'N');
}

static Item js_intl_supported_locales_of(Item* args, int argc) {
    RootFrame roots(3);
    Rooted<Item> locales_root(roots,
        argc > 0 && args ? args[0] : make_js_undefined());
    Rooted<Item> locale_root(roots, ItemNull);
    Rooted<Item> result_root(roots, js_array_new(0));
    if (get_type_id(locales_root.get()) == LMD_TYPE_UNDEFINED) {
        return result_root.get();
    }

    bool emitted_english = false;
    if (get_type_id(locales_root.get()) == LMD_TYPE_STRING) {
        locale_root.set(locales_root.get());
        if (js_intl_number_format_is_available_locale(locale_root.get())) {
            js_array_push(result_root.get(), js_make_string_len("en", 2));
        }
        return result_root.get();
    }
    if (get_type_id(locales_root.get()) != LMD_TYPE_ARRAY) {
        if (get_type_id(locales_root.get()) == LMD_TYPE_NULL) {
            return js_throw_type_error("Cannot convert null to object");
        }
        // Array-like locale objects with no indexed entries produce no
        // supported locales until the runtime gains a general locale backend.
        return result_root.get();
    }

    int64_t count = js_array_length(locales_root.get());
    for (int64_t index = 0; index < count; index++) {
        locale_root.set(js_elements_get_int(locales_root.get(), index));
        Item locale_string = js_to_string(locale_root.get());
        if (item_is_error(locale_string)) return locale_string;
        locale_root.set(locale_string);
        if (!emitted_english &&
                js_intl_number_format_is_available_locale(locale_root.get())) {
            js_array_push(result_root.get(), js_make_string_len("en", 2));
            emitted_english = true;
        }
    }
    return result_root.get();
}

static Item js_intl_construct_plain_object(Item new_target, uint64_t* result_home) {
    JS_ROOTS(roots, target_root, new_target, result_root, js_new_object());
    Item result = js_apply_constructed_default_prototype(result_root.get(),
        target_root.get(), JS_CLASS_OBJECT);
    if (result_home) *result_home = result.item;
    return result;
}

static unsigned char js_intl_ascii_case(unsigned char value, bool upper = false) {
    if (value >= 'A' && value <= 'Z') value += 'a' - 'A';
    return upper && value >= 'a' && value <= 'z' ? value + 'A' - 'a' : value;
}

// locale records contain syntax-derived data; all published strings stay precisely rooted.
struct JsLocaleSubtag { char* text; size_t length; };

static bool js_locale_subtag_matches(const char* text, size_t length, bool alpha, bool digit) {
    if (!length) return false;
    for (size_t i = 0; i < length; i++) {
        char c = text[i];
        if (!(alpha && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) &&
                !(digit && c >= '0' && c <= '9')) return false;
    }
    return true;
}

static Item js_intl_locale_record(Item tag, Item options) {
    RootFrame roots(7);
    Rooted<Item> input(roots, tag), opts(roots, options), record(roots, ItemNull);
    Rooted<Item> language(roots, ItemNull), script(roots, ItemNull), region(roots, ItemNull), value(roots, ItemNull);
    if (get_type_id(input.get()) != LMD_TYPE_STRING && !js_is_object_value(input.get()))
        return js_throw_type_error("Locale tag must be a string or object");
    input.set(js_to_string(input.get()));
    JS_RETURN_IF_ERROR(input.get());
    String* text = it2s(input.get());
    lam::Temp<char> copy = lam::temp_array<char>((size_t)text->len + 1, MEM_CAT_TEMP);
    lam::Temp<JsLocaleSubtag> subtags = lam::temp_array_zero<JsLocaleSubtag>((size_t)text->len / 2 + 1, MEM_CAT_TEMP);
    if (!copy || !subtags) return ItemError;
    memcpy(copy.get(), text->chars, text->len);
    copy.get()[text->len] = 0;
    size_t count = 0, start = 0;
    for (size_t i = 0; i <= text->len; i++) {
        if (i != text->len && copy.get()[i] != '-') continue;
        size_t length = i - start;
        if (!length || length > 8 || !js_locale_subtag_matches(copy.get() + start, length, true, true))
            return js_throw_range_error("Invalid language tag");
        subtags.get()[count++] = {copy.get() + start, length};
        copy.get()[i] = 0;
        for (size_t j = start; j < i; j++)
            copy.get()[j] = js_intl_ascii_case(copy.get()[j]);
        start = i + 1;
    }
    JsLocaleSubtag* tags = subtags.get();
    if (tags[0].length < 2 || tags[0].length == 4 ||
            !js_locale_subtag_matches(tags[0].text, tags[0].length, true, false))
        return js_throw_range_error("Invalid locale language");
    size_t cursor = 1, script_index = 0, region_index = 0;
    if (cursor < count && tags[cursor].length == 4 &&
            js_locale_subtag_matches(tags[cursor].text, 4, true, false)) script_index = cursor++;
    if (cursor < count && ((tags[cursor].length == 2 &&
            js_locale_subtag_matches(tags[cursor].text, 2, true, false)) ||
            (tags[cursor].length == 3 && js_locale_subtag_matches(tags[cursor].text, 3, false, true))))
        region_index = cursor++;
    size_t variants = cursor;
    for (; cursor < count && tags[cursor].length > 1; cursor++) {
        size_t length = tags[cursor].length;
        if (length < 5 && !(length == 4 && tags[cursor].text[0] >= '0' && tags[cursor].text[0] <= '9'))
            return js_throw_range_error("Invalid locale variant");
        for (size_t previous = variants; previous < cursor; previous++)
            if (strcmp(tags[previous].text, tags[cursor].text) == 0)
                return js_throw_range_error("Duplicate locale variant");
    }
    size_t extensions = cursor;
    uint64_t seen_extensions = 0;
    while (cursor < count) {
        JsLocaleSubtag extension = tags[cursor++];
        if (extension.length != 1)
            return js_throw_range_error("Unsupported locale extension");
        if (extension.text[0] == 'x') {
            if (cursor == count) return js_throw_range_error("Empty locale private use");
            break;
        }
        unsigned char name = extension.text[0];
        unsigned bit = name >= 'a' ? name - 'a' + 10 : name - '0';
        uint64_t mask = UINT64_C(1) << bit;
        if (seen_extensions & mask) return js_throw_range_error("Duplicate locale extension");
        seen_extensions |= mask;
        size_t first = cursor;
        while (cursor < count && tags[cursor].length > 1) cursor++;
        if (cursor == first) return js_throw_range_error("Empty locale extension");
    }
    language.set(js_make_string_len(tags[0].text, tags[0].length));
    if (script_index) {
        tags[script_index].text[0] = js_intl_ascii_case(tags[script_index].text[0], true);
        script.set(js_make_string_len(tags[script_index].text, 4));
    }
    if (region_index) {
        for (size_t i = 0; i < tags[region_index].length; i++)
            tags[region_index].text[i] = js_intl_ascii_case(tags[region_index].text[i], true);
        region.set(js_make_string_len(tags[region_index].text, tags[region_index].length));
    }
    if (get_type_id(opts.get()) == LMD_TYPE_NULL) return js_throw_type_error("Locale options cannot be null");
    Rooted<Item>* fields[] = {&language, &script, &region};
    const char* names[] = {"language", "script", "region"};
    if (get_type_id(opts.get()) != LMD_TYPE_UNDEFINED) {
        for (size_t i = 0; i < 3; i++) {
            value.set(js_get_key_cstr(opts.get(), names[i]));
            JS_RETURN_IF_ERROR(value.get());
            if (get_type_id(value.get()) == LMD_TYPE_UNDEFINED) continue;
            value.set(js_to_string(value.get()));
            JS_RETURN_IF_ERROR(value.get());
            String* part = it2s(value.get());
            bool valid = i == 0 ? part->len >= 2 && part->len <= 8 && part->len != 4 &&
                js_locale_subtag_matches(part->chars, part->len, true, false) : i == 1 ?
                part->len == 4 && js_locale_subtag_matches(part->chars, 4, true, false) :
                (part->len == 2 && js_locale_subtag_matches(part->chars, 2, true, false)) ||
                (part->len == 3 && js_locale_subtag_matches(part->chars, 3, false, true));
            if (!valid) return js_throw_range_error("Invalid locale option");
            char normalized[9];
            for (size_t j = 0; j < part->len; j++) {
                normalized[j] = js_intl_ascii_case(part->chars[j], i == 2 || (i == 1 && j == 0));
            }
            fields[i]->set(js_make_string_len(normalized, part->len));
        }
    }
    record.set(js_array_new(0));
    js_set_prototype(record.get(), ItemNull);
    StrBuf* canonical = strbuf_new();
    if (!canonical) return ItemError;
    for (Rooted<Item>* field : fields) if (get_type_id(field->get()) == LMD_TYPE_STRING) {
        if (canonical->length) strbuf_append_char(canonical, '-');
        String* part = it2s(field->get());
        strbuf_append_str_n(canonical, part->chars, part->len);
    }
    for (size_t i = variants; i < extensions; i++) {
        strbuf_append_char(canonical, '-'); strbuf_append_str(canonical, tags[i].text);
    }
    value.set(js_make_string_len(canonical->str, canonical->length));
    js_array_push(record.get(), value.get()); // reserve the full tag before appending extensions.
    js_array_push(record.get(), value.get());
    for (Rooted<Item>* field : fields)
        js_array_push(record.get(), field->get().item == ItemNull.item ? make_js_undefined() : field->get());
    for (size_t i = extensions; i < count; i++) {
        strbuf_append_char(canonical, '-'); strbuf_append_str(canonical, tags[i].text);
    }
    value.set(js_strbuf_take_item(canonical));
    js_set_key_default(record.get(), (Item){.item = i2it(JS_INTL_LOCALE_TAG)}, value.get());
    return record.get();
}

Item js_intl_requested_locales(Item source) {
    RootFrame roots(6);
    Rooted<Item> input(roots, source), result(roots, js_array_new(0));
    Rooted<Item> key(roots, ItemNull), value(roots, ItemNull), record(roots, ItemNull), tag(roots, ItemNull);
    JS_RETURN_IF_ERROR(result.get());
    if (get_type_id(input.get()) == LMD_TYPE_UNDEFINED) return result.get();
    bool single = get_type_id(input.get()) == LMD_TYPE_STRING || js_object_has_class(input.get(), JS_CLASS_INTL_LOCALE);
    int64_t count = 1;
    if (!single) {
        JS_RETURN_IF_ERROR(js_require_object_coercible(input.get()));
        input.set(js_to_object(input.get()));
        JS_RETURN_IF_ERROR(input.get());
        Item length_key = ItemNull;
        JS_RETURN_IF_ERROR(js_array_get_length_status(input.get(), &length_key, &count));
    }
    for (int64_t index = 0; index < count; ++index) {
        if (single) value.set(input.get());
        else {
            key.set(js_property_index_key(index));
            Item present = js_has_property(input.get(), js_property_lane_for_canonical_key(key.get()), key.get());
            JS_RETURN_IF_ERROR(present);
            if (!it2b(present)) continue;
            value.set(js_get_key_default(input.get(), key.get()));
            JS_RETURN_IF_ERROR(value.get());
        }
        if (js_object_has_class(value.get(), JS_CLASS_INTL_LOCALE)) {
            record.set(js_native_private_array_state(value.get(), JS_CLASS_INTL_LOCALE,
                JS_INTL_LOCALE_FIELDS, "Illegal Intl.Locale receiver"));
        } else record.set(js_intl_locale_record(value.get(), make_js_undefined()));
        JS_RETURN_IF_ERROR(record.get());
        tag.set(js_elements_get_int(record.get(), JS_INTL_LOCALE_TAG));
        bool duplicate = false;
        for (int64_t i = 0; i < js_array_length(result.get()); ++i) {
            Item earlier = js_elements_get_int(result.get(), i);
            duplicate = js_same_value_zero(tag.get(), js_elements_get_int(earlier, JS_INTL_LOCALE_TAG));
            if (duplicate) break;
        }
        if (!duplicate) JS_RETURN_IF_ERROR(js_array_push(result.get(), record.get()));
    }
    return result.get();
}

Item js_intl_string_option(Item options, const char* name, const char* const* choices,
                            size_t count, int* index, const char* message) {
    if (get_type_id(options) == LMD_TYPE_UNDEFINED) return ItemNull;
    RootFrame roots(2);
    Rooted<Item> owner(roots, options), value(roots, js_get_key_cstr(owner.get(), name));
    JS_RETURN_IF_ERROR(value.get());
    if (get_type_id(value.get()) == LMD_TYPE_UNDEFINED) return ItemNull;
    value.set(js_to_string(value.get()));
    JS_RETURN_IF_ERROR(value.get());
    String* text = it2s(value.get());
    for (size_t i = 0; i < count; ++i) {
        size_t length = strlen(choices[i]);
        if (text->len == length && memcmp(text->chars, choices[i], length) == 0) {
            *index = (int)i;
            return ItemNull;
        }
    }
    return js_throw_range_error(message);
}

Item js_intl_coerce_options(Item source) {
    if (get_type_id(source) == LMD_TYPE_UNDEFINED) return js_object_create(ItemNull);
    JS_RETURN_IF_ERROR(js_require_object_coercible(source));
    return js_to_object(source);
}

Item js_intl_install_service(Item owner, const char* name, const char* tag,
                              JsNativeConstructBody construct, const JsIntlServiceMethod* methods,
                              size_t method_count) {
    RootFrame roots(4);
    Rooted<Item> intl(roots, owner), constructor(roots,
        js_new_native_body_constructor(js_intrinsic_ctor_requires_new_call_body, construct, 0));
    JS_RETURN_IF_ERROR(constructor.get());
    Rooted<Item> prototype(roots, js_new_object()), method(roots, ItemNull);
    JS_RETURN_IF_ERROR(prototype.get());
    js_set_function_name(constructor.get(), js_name_item(name));
    JS_RETURN_IF_ERROR(js_initialize_native_constructor_prototype(constructor.get(), prototype.get()));
    JS_RETURN_IF_ERROR(js_set_key_cstr(prototype.get(), "constructor", constructor.get()));
    js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
    for (size_t i = 0; i < method_count; ++i) {
        const JsIntlServiceMethod& entry = methods[i];
        method.set(js_new_native_payload_function(entry.body, 0, entry.arity));
        JS_RETURN_IF_ERROR(method.get());
        js_set_function_name(method.get(), js_name_item(entry.name));
        Item target = entry.is_static ? constructor.get() : prototype.get();
        JS_RETURN_IF_ERROR(js_set_key_cstr(target, entry.name, method.get()));
        js_mark_non_enumerable(target, js_name_item(entry.name));
    }
    js_namespace_set_to_string_tag(prototype.get(), tag, strlen(tag));
    JS_RETURN_IF_ERROR(js_set_key_cstr(intl.get(), name, constructor.get()));
    js_mark_non_enumerable(intl.get(), js_name_item(name));
    return constructor.get();
}

static Item js_intl_locale_get(Item callee, Item receiver, Item*, int, uint64_t*) {
    RootFrame roots(1);
    Rooted<Item> record(roots, js_native_private_array_state(receiver, JS_CLASS_INTL_LOCALE,
        JS_INTL_LOCALE_FIELDS, "Illegal Intl.Locale receiver"));
    JS_RETURN_IF_ERROR(record.get());
    return js_elements_get_int(record.get(), (int)js_fn_native((JsFunction*)callee.function)->target.bits);
}

static Item js_intl_locale_construct_body(Item callee, Item* args, int argc,
        Item new_target, uint64_t* result_home) {
    RootFrame roots(5);
    Rooted<Item> constructor(roots, callee), target(roots, new_target);
    Rooted<Item> record(roots, js_intl_locale_record(argc ? args[0] : make_js_undefined(),
        argc > 1 ? args[1] : make_js_undefined()));
    JS_RETURN_IF_ERROR(record.get());
    Rooted<Item> key(roots, js_private_key_for_class(constructor.get(), js_name_item("#IntlLocale")));
    JS_RETURN_IF_ERROR(key.get());
    Rooted<Item> result(roots, js_native_private_array_object(JS_CLASS_INTL_LOCALE, key.get(), record.get(), ItemNull));
    JS_RETURN_IF_ERROR(result.get());
    result.set(js_apply_constructed_default_prototype(result.get(), target.get(), JS_CLASS_INTL_LOCALE));
    if (result_home) *result_home = result.get().item;
    return result.get();
}

struct JsIntlLocaleLsr { char language[9], script[5], region[4]; };

static size_t js_intl_locale_lsr_write(char* output, const JsIntlLocaleLsr* value, unsigned mask) {
    const char* parts[] = {value->language, mask & 1 ? value->script : "", mask & 2 ? value->region : ""};
    size_t length = 0;
    for (const char* part : parts) if (*part) {
        if (length) output[length++] = '-';
        size_t count = strlen(part);
        memcpy(output + length, part, count);
        length += count;
    }
    output[length] = 0;
    return length;
}

static bool js_intl_locale_add_likely(JsIntlLocaleLsr* value) {
    if (strcmp(value->script, "Zzzz") == 0) value->script[0] = 0;
    if (strcmp(value->region, "ZZ") == 0) value->region[0] = 0;
    if (strcmp(value->language, "und") != 0 && *value->script && *value->region) return true;
    // CLDR lookup retains supplied subtags; unknown languages do not inherit English defaults.
    const unsigned masks[] = {3, 1, 2, 0};
    for (unsigned mask : masks) {
        char key[20];
        js_intl_locale_lsr_write(key, value, mask);
        size_t low = 0, high = sizeof(js_intl_likely_subtags) / sizeof(js_intl_likely_subtags[0]);
        while (low < high) {
            size_t middle = low + (high - low) / 2;
            const JsIntlLikelySubtag* entry = &js_intl_likely_subtags[middle];
            int order = strcmp(key, entry->source);
            if (order < 0) high = middle;
            else if (order > 0) low = middle + 1;
            else {
                const char* script = strchr(entry->target, '-') + 1;
                const char* region = strchr(script, '-') + 1;
                if (strcmp(value->language, "und") == 0) {
                    size_t length = script - entry->target - 1;
                    memcpy(value->language, entry->target, length);
                    value->language[length] = 0;
                }
                if (!*value->script) { memcpy(value->script, script, 4); value->script[4] = 0; }
                if (!*value->region) strcpy(value->region, region);
                return true;
            }
        }
    }
    return false;
}

static Item js_intl_locale_likely(Item callee, Item receiver, Item*, int, uint64_t*) {
    RootFrame roots(3);
    Rooted<Item> record(roots, js_native_private_array_state(receiver, JS_CLASS_INTL_LOCALE,
        JS_INTL_LOCALE_FIELDS, "Illegal Intl.Locale receiver"));
    JS_RETURN_IF_ERROR(record.get());
    Rooted<Item> constructor(roots, ((JsFunction*)callee.function)->env[0]);
    Rooted<Item> tag(roots, js_elements_get_int(record.get(), JS_INTL_LOCALE_TAG));
    JsIntlLocaleLsr original = {};
    char* parts[] = {original.language, original.script, original.region};
    size_t suffix = 0;
    for (int i = 0; i < 3; i++) {
        Item field = js_elements_get_int(record.get(), JS_INTL_LOCALE_LANGUAGE + i);
        if (get_type_id(field) != LMD_TYPE_STRING) continue;
        String* text = it2s(field);
        memcpy(parts[i], text->chars, text->len);
        suffix += text->len + (i ? 1 : 0);
    }
    JsIntlLocaleLsr selected = original;
    if (js_intl_locale_add_likely(&selected)) {
        if (js_fn_native((JsFunction*)callee.function)->target.bits) {
            // minimization favors the region and compares maximized triples, preserving the suffix.
            JsIntlLocaleLsr maximal = selected;
            char maximum[20];
            js_intl_locale_lsr_write(maximum, &maximal, 3);
            const unsigned masks[] = {0, 2, 1};
            for (unsigned mask : masks) {
                JsIntlLocaleLsr trial = maximal;
                if (!(mask & 1)) trial.script[0] = 0;
                if (!(mask & 2)) trial.region[0] = 0;
                JsIntlLocaleLsr expanded = trial;
                char candidate[20];
                if (!js_intl_locale_add_likely(&expanded)) continue;
                js_intl_locale_lsr_write(candidate, &expanded, 3);
                if (strcmp(candidate, maximum) == 0) {
                    selected = trial;
                    break;
                }
            }
        }
        char prefix[20];
        size_t length = js_intl_locale_lsr_write(prefix, &selected, 3);
        StrBuf* buffer = strbuf_new();
        if (!buffer) return ItemError;
        strbuf_append_str_n(buffer, prefix, length);
        String* source = it2s(tag.get());
        strbuf_append_str_n(buffer, source->chars + suffix, source->len - suffix);
        tag.set(js_strbuf_take_item(buffer));
    }
    // native closure ownership keeps the intrinsic constructor independent of public replacement.
    Item argument = tag.get();
    return js_construct_value(constructor.get(), &argument, 1, constructor.get(), nullptr, false);
}

static Item js_intl_locale_install(Item intl) {
    RootFrame roots(4);
    Rooted<Item> owner(roots, intl), constructor(roots, js_new_native_body_constructor(
        js_intrinsic_ctor_requires_new_call_body, js_intl_locale_construct_body, 1));
    Rooted<Item> prototype(roots, js_new_object()), getter(roots, ItemNull);
    js_set_function_name(constructor.get(), js_name_item("Locale"));
    JS_RETURN_IF_ERROR(js_initialize_native_constructor_prototype(constructor.get(), prototype.get()));
    js_set_key_cstr(prototype.get(), "constructor", constructor.get());
    js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
    const char* properties[] = {"toString", "baseName", "language", "script", "region"};
    for (size_t i = 0; i < JS_INTL_LOCALE_FIELDS; i++) {
        getter.set(js_new_native_payload_function(js_intl_locale_get, i, 0));
        js_set_function_name(getter.get(), js_name_item(properties[i]));
        if (i == JS_INTL_LOCALE_TAG) {
            js_set_key_cstr(prototype.get(), properties[i], getter.get());
            js_mark_non_enumerable(prototype.get(), js_name_item(properties[i]));
        } else js_install_native_accessor(prototype.get(), js_name_item(properties[i]), getter.get(), ItemNull, JSPD_NON_ENUMERABLE);
    }
    const char* methods[] = {"maximize", "minimize"};
    for (unsigned i = 0; i < 2; i++) {
        Item* environment = js_alloc_env1(constructor.get());
        if (!environment) return ItemError;
        getter.set(js_new_native_payload_function(js_intl_locale_likely, i, 0, environment, 1));
        js_set_function_name(getter.get(), js_name_item(methods[i]));
        js_set_key_cstr(prototype.get(), methods[i], getter.get());
        js_mark_non_enumerable(prototype.get(), js_name_item(methods[i]));
    }
    js_namespace_set_to_string_tag(prototype.get(), "Intl.Locale", 11);
    js_set_key_cstr(owner.get(), "Locale", constructor.get());
    return constructor.get();
}

enum JsIntlNumberField { JS_INTL_NUMBER_LOCALE, JS_INTL_NUMBER_GROUP,
    JS_INTL_NUMBER_MIN_INTEGER, JS_INTL_NUMBER_MIN_FRACTION, JS_INTL_NUMBER_MAX_FRACTION,
    JS_INTL_NUMBER_STRIP_ZEROS, JS_INTL_NUMBER_BOUND_FORMAT, JS_INTL_NUMBER_PERCENT,
    JS_INTL_NUMBER_COMPACT, JS_INTL_NUMBER_COMPACT_LONG, JS_INTL_NUMBER_COMPACT_DEFAULT,
    JS_INTL_NUMBER_CURRENCY, JS_INTL_NUMBER_CURRENCY_DISPLAY, JS_INTL_NUMBER_CURRENCY_SIGN,
    JS_INTL_NUMBER_FIELDS };

enum JsIntlNumberGrouping { JS_INTL_GROUP_OFF, JS_INTL_GROUP_ALWAYS, JS_INTL_GROUP_AUTO, JS_INTL_GROUP_MIN2 };
static const char* js_intl_number_group_names[] = {"", "always", "auto", "min2"};

enum JsIntlNumberStyle { JS_INTL_DECIMAL, JS_INTL_PERCENT, JS_INTL_CURRENCY };
enum JsIntlCurrencyDisplay { JS_INTL_CURRENCY_SYMBOL, JS_INTL_CURRENCY_NARROW, JS_INTL_CURRENCY_CODE, JS_INTL_CURRENCY_NAME };
static const char* const js_intl_number_styles[] = {"decimal", "percent", "currency"};
static const char* const js_intl_currency_displays[] = {"symbol", "narrowSymbol", "code", "name"};
static const char* const js_intl_currency_signs[] = {"standard", "accounting"};

struct JsIntlCurrencyDigits { const char* code; int digits; };
struct JsIntlCurrencyNames { const char* symbol; const char* narrow; const char* one; const char* other; };
struct JsIntlCurrencyCode { const char* code; uint16_t names; };
struct JsIntlCurrencyLocale { const char* name; uint16_t forms; uint16_t first; uint16_t count; };
struct JsIntlCurrencyForms {
    const char* standard;
    const char* standard_alpha;
    const char* accounting;
    const char* accounting_alpha;
    const char* number;
    const char* group;
    const char* decimal;
    const char* minus;
    const char* name_separator;
};

#include "js_intl_currency_data.h"

template <typename Entry>
static const Entry* js_intl_currency_find(const char* code, const Entry* entries, size_t count) {
    return (const Entry*)bsearch(code, entries, count, sizeof(Entry), [](const void* key, const void* entry) {
        return strcmp((const char*)key, ((const Entry*)entry)->code);
    });
}

static const JsIntlCurrencyNames* js_intl_currency_labels(const JsIntlCurrencyLocale& locale, const char* code) {
    const JsIntlCurrencyCode* names = js_intl_currency_find(code, js_intl_currency_codes + locale.first, locale.count);
    if (!names && locale.first) {
        const auto& english = js_intl_currency_locales[0];
        names = js_intl_currency_find(code, js_intl_currency_codes + english.first, english.count);
    }
    return names ? &js_intl_currency_names[names->names] : nullptr;
}

static Item js_intl_number_currency_option(Item options) {
    if (get_type_id(options) == LMD_TYPE_UNDEFINED) return options;
    RootFrame roots(1);
    Rooted<Item> value(roots, js_get_key_cstr(options, "currency"));
    JS_RETURN_IF_ERROR(value.get());
    if (get_type_id(value.get()) == LMD_TYPE_UNDEFINED) return value.get();
    value.set(js_to_string(value.get()));
    JS_RETURN_IF_ERROR(value.get());
    String* text = it2s(value.get());
    char code[4] = {};
    if (text->len != 3) return js_throw_range_error("Invalid currency code");
    for (size_t i = 0; i < 3; ++i) {
        code[i] = js_intl_ascii_case(text->chars[i], true);
        if (code[i] < 'A' || code[i] > 'Z') return js_throw_range_error("Invalid currency code");
    }
    return js_name_item(code, 3);
}

// compact decimal patterns from CLDR English; locale selection retains the existing English profile.
static const struct { int exponent; const char* short_name; const char* long_name; } js_intl_number_compact[] = {
    {0, "", ""}, {3, "K", "thousand"}, {6, "M", "million"},
    {9, "B", "billion"}, {12, "T", "trillion"}
};

static Item js_intl_number_state(Item receiver) {
    return js_native_private_array_state(receiver, JS_CLASS_INTL_NUMBER_FORMAT,
        JS_INTL_NUMBER_FIELDS, "Illegal Intl.NumberFormat receiver");
}

Item js_intl_append_part(Item parts, const char* type, Item part_value) {
    RootFrame roots(4);
    Rooted<Item> output(roots, parts), value(roots, part_value);
    JS_RETURN_IF_ERROR(value.get());
    Rooted<Item> part(roots, js_new_object()), kind(roots, js_name_item(type));
    JS_RETURN_IF_ERROR(js_create_data_property(part.get(), js_name_item("type"), kind.get()));
    JS_RETURN_IF_ERROR(js_create_data_property(part.get(), js_name_item("value"), value.get()));
    return js_array_push(output.get(), part.get());
}

static Item js_intl_number_part(Item parts, const char* type, const char* text, size_t length) {
    RootFrame roots(1);
    Rooted<Item> output(roots, parts);
    return js_intl_append_part(output.get(), type, js_make_string_len(text, length));
}

struct JsIntlNumberPattern {
    StrView before;
    StrView after;
    int primary_group = 3;
    int secondary_group = 3;
    bool leading_minus;
};

static JsIntlNumberPattern js_intl_number_pattern(const char* pattern, bool negative) {
    const char* separator = strchr(pattern, ';');
    const char* start = negative && separator ? separator + 1 : pattern;
    const char* end = separator && start == pattern ? separator : start + strlen(start);
    const char* first = start + strcspn(start, "#0");
    const char* last = first + strspn(first, "#0,.");
    JsIntlNumberPattern found = {{start, (size_t)(first - start)}, {last, (size_t)(end - last)}, 3, 3,
        negative && !separator};
    // Read the two rightmost CLDR grouping widths (e.g. #,##,##0 in en-IN).
    int digits = 0, previous_group = 0, separators = 0;
    for (const char* digit = first; digit != last && *digit != '.'; ++digit) {
        if (*digit == ',') { previous_group = digits; digits = 0; ++separators; }
        else ++digits;
    }
    if (separators) {
        found.primary_group = digits;
        found.secondary_group = separators == 1 ? digits : previous_group;
    }
    return found;
}

static bool js_intl_currency_alpha_boundary(const char* symbol, bool prefix) {
    size_t length = strlen(symbol);
    if (!length) return false;
    size_t start = prefix ? length - 1 : 0;
    while (start && ((uint8_t)symbol[start] & 0xc0) == 0x80) --start;
    uint32_t codepoint = 0;
    js_utf8_decode_codepoint(symbol, (int)length, (int)start, &codepoint);
    utf8proc_category_t category = utf8proc_category(codepoint);
    return category >= UTF8PROC_CATEGORY_LU && category <= UTF8PROC_CATEGORY_LO;
}

static JsIntlNumberPattern js_intl_currency_pattern(const JsIntlCurrencyForms& forms,
        const char* symbol, bool accounting, bool negative, bool finite) {
    const char* base = accounting ? forms.accounting : forms.standard;
    const char* alpha = accounting ? forms.accounting_alpha : forms.standard_alpha;
    const char* mark = strstr(base, "¤");
    bool currency_is_prefix = mark && mark < base + strcspn(base, "#0");
    if (finite && js_intl_currency_alpha_boundary(symbol, currency_is_prefix)) base = alpha;
    return js_intl_number_pattern(base, negative);
}

static Item js_intl_currency_affix(Item parts, StrView affix, const char* currency, const char* minus) {
    RootFrame roots(1);
    Rooted<Item> output(roots, parts);
    size_t literal_start = 0;
    for (size_t index = 0; index < affix.length;) {
        bool currency_slot = index + 2 <= affix.length && !memcmp(affix.str + index, "¤", 2);
        bool minus_slot = affix.str[index] == '-';
        if (!currency_slot && !minus_slot) { ++index; continue; }
        if (index > literal_start) {
            JS_RETURN_IF_ERROR(js_intl_number_part(output.get(), "literal",
                affix.str + literal_start, index - literal_start));
        }
        const char* value = currency_slot ? currency : minus;
        JS_RETURN_IF_ERROR(js_intl_number_part(output.get(), currency_slot ? "currency" : "minusSign", value, strlen(value)));
        index += currency_slot ? 2 : 1;
        literal_start = index;
    }
    if (literal_start < affix.length) {
        return js_intl_number_part(output.get(), "literal", affix.str + literal_start, affix.length - literal_start);
    }
    return ItemNull;
}

static Item js_intl_number_render(Item state, Item input, bool parts) {
    RootFrame roots(5);
    Rooted<Item> record(roots, state), number(roots, input), text(roots, ItemNull);
    Rooted<Item> result(roots, js_array_new(0)), part(roots, ItemNull);
    number.set(js_to_number(number.get()));
    JS_RETURN_IF_ERROR(number.get());
    double value = 0;
    if (!item_try_to_double(number.get(), &value)) return ItemError;
    bool percent = it2b(js_elements_get_int(record.get(), JS_INTL_NUMBER_PERCENT));
    bool compact = it2b(js_elements_get_int(record.get(), JS_INTL_NUMBER_COMPACT));
    bool negative = signbit(value) && !isnan(value);
    JsIntlNumberPattern pattern = {{}, {}, 3, 3, negative};
    const JsIntlCurrencyForms* forms = nullptr;
    const JsIntlCurrencyNames* names = nullptr;
    const char* label = nullptr;
    int display = JS_INTL_CURRENCY_SYMBOL;
    char code[4] = {};
    Item currency = js_elements_get_int(record.get(), JS_INTL_NUMBER_CURRENCY);
    if (get_type_id(currency) == LMD_TYPE_STRING) {
        memcpy(code, it2s(currency)->chars, 3);
        String* locale_name = it2s(js_elements_get_int(record.get(), JS_INTL_NUMBER_LOCALE));
        const JsIntlCurrencyLocale* locale = js_intl_lookup_locale({locale_name->chars, locale_name->len}, js_intl_currency_locales);
        if (!locale) locale = &js_intl_currency_locales[0];
        forms = &js_intl_currency_forms[locale->forms];
        names = js_intl_currency_labels(*locale, code);
        display = (int)it2i(js_elements_get_int(record.get(), JS_INTL_NUMBER_CURRENCY_DISPLAY));
        bool accounting = it2i(js_elements_get_int(record.get(), JS_INTL_NUMBER_CURRENCY_SIGN)) != 0;
        label = code;
        if (names && display == JS_INTL_CURRENCY_SYMBOL) label = names->symbol;
        if (names && display == JS_INTL_CURRENCY_NARROW) label = names->narrow;
        pattern = display == JS_INTL_CURRENCY_NAME ? js_intl_number_pattern(forms->number, negative) :
            js_intl_currency_pattern(*forms, label, accounting, negative, isfinite(value));
    }
    const char* minus = forms ? forms->minus : "-";
    if (pattern.leading_minus) JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), "minusSign", minus, strlen(minus)));
    if (forms) JS_RETURN_IF_ERROR(js_intl_currency_affix(result.get(), pattern.before, label, minus));
    bool singular_currency_name = false;
    if (!isfinite(value)) {
        JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), isnan(value) ? "nan" : "infinity",
            isnan(value) ? "NaN" : "\xe2\x88\x9e", 3));
    } else {
        text.set(js_to_string(number.get()));
        JS_RETURN_IF_ERROR(text.get());
        String* source = it2s(text.get());
        char significant[32]; size_t significant_count = 0;
        int decimal_position = 0; bool dot = false;
        for (size_t i = negative && source->chars[0] == '-' ? 1 : 0; i < source->len; i++) {
            char c = source->chars[i];
            if (c == '.') { dot = true; continue; }
            if (c == 'e') { decimal_position += (int)strtol(source->chars + i + 1, nullptr, 10); break; }
            if (significant_count < sizeof(significant)) significant[significant_count++] = c;
            if (!dot) decimal_position++;
        }
        size_t leading = 0;
        while (leading + 1 < significant_count && significant[leading] == '0') leading++;
        memmove(significant, significant + leading, significant_count - leading);
        significant_count -= leading; decimal_position -= (int)leading;
        // decimal shifts preserve finite extremes and avoid binary rounding from multiplication/division.
        if (percent && value != 0) decimal_position += 2;
        int minimum_integer = (int)it2i(js_elements_get_int(record.get(), JS_INTL_NUMBER_MIN_INTEGER));
        int minimum_fraction = (int)it2i(js_elements_get_int(record.get(), JS_INTL_NUMBER_MIN_FRACTION));
        int maximum_fraction = (int)it2i(js_elements_get_int(record.get(), JS_INTL_NUMBER_MAX_FRACTION));
        bool compact_default = it2b(js_elements_get_int(record.get(), JS_INTL_NUMBER_COMPACT_DEFAULT));
        int unit = compact && decimal_position > 3 ? (decimal_position - 1) / 3 : 0;
        int last_unit = (int)(sizeof(js_intl_number_compact) / sizeof(*js_intl_number_compact)) - 1;
        if (unit > last_unit) unit = last_unit;
        int fraction = 0, integer = 0;
        // binary64's decimal range, percent shift and compact rounding guard fit this buffer.
        char digits[512];
        for (;;) {
            int position = decimal_position - js_intl_number_compact[unit].exponent;
            fraction = compact_default ? (value != 0 && position < 2 ? 2 - position : 0) : maximum_fraction;
            integer = position > 0 ? position : 1;
            memset(digits, '0', sizeof(digits));
            for (size_t i = 0; i < significant_count; i++) {
                int index = integer + (int)i - position;
                if (index >= 0 && index <= integer + fraction) digits[index] = significant[i];
            }
            if (digits[integer + fraction] >= '5') {
                int index = integer + fraction - 1;
                while (index >= 0 && digits[index] == '9') digits[index--] = '0';
                if (index >= 0) digits[index]++;
                else { memmove(digits + 1, digits, integer + fraction); digits[0] = '1'; integer++; }
            }
            // rounding across 999… selects the next compact pattern, then recomputes its precision.
            if (compact && integer > 3 && unit < last_unit) { unit++; continue; }
            break;
        }
        bool whole = true;
        for (int i = 0; i < fraction; i++) if (digits[integer + i] != '0') whole = false;
        if (whole && it2b(js_elements_get_int(record.get(), JS_INTL_NUMBER_STRIP_ZEROS))) minimum_fraction = 0;
        while (fraction > minimum_fraction && digits[integer + fraction - 1] == '0') fraction--;
        // English names follow the rounded quantity and its visible fraction digits.
        singular_currency_name = fraction == 0 && integer == 1 && digits[0] == '1';
        if (integer < minimum_integer) {
            int padding = minimum_integer - integer;
            memmove(digits + padding, digits, integer + fraction);
            memset(digits, '0', padding); integer = minimum_integer;
        }
        int group_mode = (int)it2i(js_elements_get_int(record.get(), JS_INTL_NUMBER_GROUP));
        bool minimum_two = group_mode == JS_INTL_GROUP_MIN2 || (compact && group_mode == JS_INTL_GROUP_AUTO);
        bool grouping = group_mode != JS_INTL_GROUP_OFF && (!minimum_two || integer >= pattern.primary_group + 2);
        const char* group = forms ? forms->group : ",";
        const char* decimal = forms ? forms->decimal : ".";
        for (int start = 0; start < integer;) {
            int remaining = integer - start;
            int length = remaining;
            if (grouping && remaining > pattern.primary_group) {
                length = start ? pattern.secondary_group :
                    (remaining - pattern.primary_group - 1) % pattern.secondary_group + 1;
            }
            JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), "integer", digits + start, length));
            start += length;
            if (start < integer) JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), "group", group, strlen(group)));
        }
        if (fraction) {
            JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), "decimal", decimal, strlen(decimal)));
            JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), "fraction", digits + integer, fraction));
        }
        if (unit) {
            bool long_name = it2b(js_elements_get_int(record.get(), JS_INTL_NUMBER_COMPACT_LONG));
            const char* name = long_name ? js_intl_number_compact[unit].long_name : js_intl_number_compact[unit].short_name;
            if (long_name) JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), "literal", " ", 1));
            JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), "compact", name, strlen(name)));
        }
    }
    if (percent) JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), "percentSign", "%", 1));
    if (forms) {
        JS_RETURN_IF_ERROR(js_intl_currency_affix(result.get(), pattern.after, label, minus));
        if (display == JS_INTL_CURRENCY_NAME) {
            const char* name = names ? (singular_currency_name ? names->one : names->other) : code;
            JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), "literal", forms->name_separator, strlen(forms->name_separator)));
            JS_RETURN_IF_ERROR(js_intl_number_part(result.get(), "currency", name, strlen(name)));
        }
    }
    if (parts) return result.get();
    StrBuf* buffer = strbuf_new();
    if (!buffer) return ItemError;
    for (int64_t i = 0; i < js_array_length(result.get()); i++) {
        part.set(js_get_key_cstr(js_elements_get_int(result.get(), i), "value"));
        String* value = it2s(part.get());
        strbuf_append_str_n(buffer, value->chars, value->len);
    }
    return js_strbuf_take_item(buffer);
}

static Item js_intl_number_bound_format(Item callee, Item, Item* args, int argc, uint64_t*) {
    return js_intl_number_render(((JsFunction*)callee.function)->env[0],
        argc ? args[0] : make_js_undefined(), false);
}
static Item js_intl_number_format_format(Item receiver, Item*, int) {
    RootFrame roots(2);
    Rooted<Item> record(roots, js_intl_number_state(receiver)), method(roots, ItemNull);
    JS_RETURN_IF_ERROR(record.get());
    method.set(js_elements_get_int(record.get(), JS_INTL_NUMBER_BOUND_FORMAT));
    if (get_type_id(method.get()) == LMD_TYPE_FUNC) return method.get();
    Item* environment = js_alloc_env1(record.get());
    if (!environment) return ItemError;
    method.set(js_new_native_payload_function(js_intl_number_bound_format, 0, 1, environment, 1));
    js_set_function_name(method.get(), js_name_item(""));
    js_set_key_default(record.get(), (Item){.item = i2it(JS_INTL_NUMBER_BOUND_FORMAT)}, method.get());
    return method.get();
}
static Item js_intl_number_format_parts(Item receiver, Item* args, int argc) {
    RootFrame roots(2);
    Rooted<Item> input(roots, argc ? args[0] : make_js_undefined());
    Rooted<Item> record(roots, js_intl_number_state(receiver));
    JS_RETURN_IF_ERROR(record.get());
    return js_intl_number_render(record.get(), input.get(), true);
}
static Item js_intl_number_format_options(Item receiver, Item*, int) {
    RootFrame roots(3);
    Rooted<Item> record(roots, js_intl_number_state(receiver));
    JS_RETURN_IF_ERROR(record.get());
    Rooted<Item> result(roots, js_new_object()), value(roots, ItemNull);
    bool compact = it2b(js_elements_get_int(record.get(), JS_INTL_NUMBER_COMPACT));
    bool compact_default = it2b(js_elements_get_int(record.get(), JS_INTL_NUMBER_COMPACT_DEFAULT));
    bool currency = get_type_id(js_elements_get_int(record.get(), JS_INTL_NUMBER_CURRENCY)) == LMD_TYPE_STRING;
    const char* numeric[] = {"locale", "useGrouping", "minimumIntegerDigits", "minimumFractionDigits", "maximumFractionDigits"};
    for (size_t i = 0; i < sizeof(numeric) / sizeof(*numeric); i++) {
        value.set(js_elements_get_int(record.get(), i));
        if (i == JS_INTL_NUMBER_GROUP) {
            int mode = (int)it2i(value.get());
            value.set(mode ? js_name_item(js_intl_number_group_names[mode]) : (Item){.item = ITEM_FALSE});
        }
        JS_RETURN_IF_ERROR(js_create_data_property(result.get(), js_name_item(numeric[i]), value.get()));
    }
    const char* style = currency ? "currency" :
        it2b(js_elements_get_int(record.get(), JS_INTL_NUMBER_PERCENT)) ? "percent" : "decimal";
    const struct { const char* name; const char* value; } settings[] = {
        {"numberingSystem", "latn"}, {"style", style},
        {"notation", compact ? "compact" : "standard"},
        {"signDisplay", "auto"}, {"roundingMode", "halfExpand"},
        {"roundingPriority", compact_default ? "morePrecision" : "auto"}
    };
    for (const auto& setting : settings)
        JS_RETURN_IF_ERROR(js_create_data_property(result.get(), js_name_item(setting.name), js_name_item(setting.value)));
    if (currency) {
        const struct { const char* name; JsIntlNumberField field; const char* const* choices; } fields[] = {
            {"currency", JS_INTL_NUMBER_CURRENCY, nullptr},
            {"currencyDisplay", JS_INTL_NUMBER_CURRENCY_DISPLAY, js_intl_currency_displays},
            {"currencySign", JS_INTL_NUMBER_CURRENCY_SIGN, js_intl_currency_signs},
        };
        for (const auto& field : fields) {
            value.set(js_elements_get_int(record.get(), field.field));
            if (field.choices) value.set(js_name_item(field.choices[it2i(value.get())]));
            JS_RETURN_IF_ERROR(js_create_data_property(result.get(), js_name_item(field.name), value.get()));
        }
    }
    if (compact) {
        value.set(js_name_item(it2b(js_elements_get_int(record.get(), JS_INTL_NUMBER_COMPACT_LONG)) ? "long" : "short"));
        JS_RETURN_IF_ERROR(js_create_data_property(result.get(), js_name_item("compactDisplay"), value.get()));
    }
    if (compact_default) {
        JS_RETURN_IF_ERROR(js_create_data_property(result.get(), js_name_item("minimumSignificantDigits"), (Item){.item = i2it(1)}));
        JS_RETURN_IF_ERROR(js_create_data_property(result.get(), js_name_item("maximumSignificantDigits"), (Item){.item = i2it(2)}));
    }
    value.set(js_name_item(it2b(js_elements_get_int(record.get(), JS_INTL_NUMBER_STRIP_ZEROS)) ? "stripIfInteger" : "auto"));
    JS_RETURN_IF_ERROR(js_create_data_property(result.get(), js_name_item("trailingZeroDisplay"), value.get()));
    JS_RETURN_IF_ERROR(js_create_data_property(result.get(), js_name_item("roundingIncrement"), (Item){.item = i2it(1)}));
    return result.get();
}

static Item js_intl_number_format_construct_body(Item callee, Item* args,
        int argc, Item new_target, uint64_t* result_home) {
    RootFrame roots(8);
    Rooted<Item> constructor(roots, callee), target(roots, new_target);
    Rooted<Item> locales(roots, argc ? args[0] : make_js_undefined());
    Rooted<Item> options(roots, argc > 1 ? args[1] : make_js_undefined());
    Rooted<Item> record(roots, js_array_new(0)), value(roots, ItemNull), result(roots, ItemNull);
    js_set_prototype(record.get(), ItemNull);
    if (get_type_id(locales.get()) == LMD_TYPE_ARRAY) locales.set(js_elements_get_int(locales.get(), 0));
    if (get_type_id(locales.get()) == LMD_TYPE_UNDEFINED) value.set(js_name_item("en"));
    else {
        value.set(js_intl_locale_record(locales.get(), make_js_undefined()));
        JS_RETURN_IF_ERROR(value.get());
        Item language = js_elements_get_int(value.get(), JS_INTL_LOCALE_LANGUAGE);
        value.set(js_string_equals(language, "en") ? js_elements_get_int(value.get(), JS_INTL_LOCALE_TAG) : js_name_item("en"));
    }
    js_array_push(record.get(), value.get());
    if (get_type_id(options.get()) == LMD_TYPE_NULL) return js_throw_type_error("NumberFormat options cannot be null");
    int style = JS_INTL_DECIMAL, currency_display = JS_INTL_CURRENCY_SYMBOL, currency_sign = 0;
    JS_RETURN_IF_ERROR(js_intl_string_option(options.get(), "style", js_intl_number_styles, &style, "Unsupported NumberFormat option"));
    Rooted<Item> currency(roots, js_intl_number_currency_option(options.get()));
    JS_RETURN_IF_ERROR(currency.get());
    if (style == JS_INTL_CURRENCY && get_type_id(currency.get()) == LMD_TYPE_UNDEFINED)
        return js_throw_type_error("Currency style requires a currency code");
    JS_RETURN_IF_ERROR(js_intl_string_option(options.get(), "currencyDisplay", js_intl_currency_displays,
        &currency_display, "Invalid NumberFormat currencyDisplay"));
    JS_RETURN_IF_ERROR(js_intl_string_option(options.get(), "currencySign", js_intl_currency_signs,
        &currency_sign, "Invalid NumberFormat currencySign"));
    bool percent = style == JS_INTL_PERCENT, compact = false, long_compact = false;
    const struct { const char* name; const char* supported; const char* alternate; bool* selected; } strings[] = {
        {"notation", "standard", "compact", &compact},
        {"compactDisplay", "short", "long", &long_compact}, {"signDisplay", "auto", nullptr, nullptr},
        {"numberingSystem", "latn", nullptr, nullptr}, {"roundingMode", "halfExpand", nullptr, nullptr},
        {"roundingPriority", "auto", nullptr, nullptr}
    };
    if (get_type_id(options.get()) != LMD_TYPE_UNDEFINED) for (const auto& option : strings) {
        value.set(js_get_key_cstr(options.get(), option.name)); JS_RETURN_IF_ERROR(value.get());
        if (get_type_id(value.get()) == LMD_TYPE_UNDEFINED) continue;
        value.set(js_to_string(value.get())); JS_RETURN_IF_ERROR(value.get());
        if (js_string_equals(value.get(), option.supported)) continue;
        if (!option.alternate || !js_string_equals(value.get(), option.alternate))
            return js_throw_range_error("Unsupported NumberFormat option");
        *option.selected = true;
    }
    if (compact && style == JS_INTL_CURRENCY)
        return js_throw_range_error("Compact currency notation is unavailable");
    value.set(get_type_id(options.get()) == LMD_TYPE_UNDEFINED ? make_js_undefined() : js_get_key_cstr(options.get(), "useGrouping"));
    JS_RETURN_IF_ERROR(value.get());
    int group_default = compact ? JS_INTL_GROUP_MIN2 : JS_INTL_GROUP_AUTO, group = group_default;
    if (get_type_id(value.get()) == LMD_TYPE_STRING) {
        if (!js_string_equals(value.get(), "true") && !js_string_equals(value.get(), "false")) {
            for (group = JS_INTL_GROUP_ALWAYS; group <= JS_INTL_GROUP_MIN2; group++)
                if (js_string_equals(value.get(), js_intl_number_group_names[group])) break;
            if (group > JS_INTL_GROUP_MIN2) return js_throw_range_error("Invalid NumberFormat useGrouping");
        }
    } else if (get_type_id(value.get()) != LMD_TYPE_UNDEFINED)
        group = js_is_truthy(value.get()) ? JS_INTL_GROUP_ALWAYS : JS_INTL_GROUP_OFF;
    js_array_push(record.get(), (Item){.item = i2it(group)});
    int minimum_default = 0, maximum_default = percent ? 0 : 3;
    if (style == JS_INTL_CURRENCY) {
        const auto* digits = js_intl_currency_find(it2s(currency.get())->chars, js_intl_currency_digits,
            sizeof(js_intl_currency_digits) / sizeof(*js_intl_currency_digits));
        minimum_default = maximum_default = digits ? digits->digits : js_intl_currency_default_digits;
    }
    const struct { const char* name; int low; int high; } digit_options[] = {
        {"minimumIntegerDigits", 1, 21}, {"minimumFractionDigits", 0, 100}, {"maximumFractionDigits", 0, 100},
    };
    int digits[] = {1, -1, -1};
    if (get_type_id(options.get()) != LMD_TYPE_UNDEFINED) for (size_t i = 0; i < sizeof(digits) / sizeof(*digits); ++i) {
        const auto& option = digit_options[i];
        value.set(js_get_key_cstr(options.get(), option.name)); JS_RETURN_IF_ERROR(value.get());
        if (get_type_id(value.get()) == LMD_TYPE_UNDEFINED) continue;
        value.set(js_to_number(value.get())); JS_RETURN_IF_ERROR(value.get());
        double number = it2d(value.get());
        if (!isfinite(number) || number < option.low || number > option.high)
            return js_throw_range_error("Invalid NumberFormat digit option");
        digits[i] = (int)floor(number);
    }
    // ECMA-402 derives each omitted bound from the supplied bound and the style's defaults.
    bool fraction_options = digits[1] >= 0 || digits[2] >= 0;
    if (digits[1] < 0) digits[1] = digits[2] >= 0 && digits[2] < minimum_default ? digits[2] : minimum_default;
    if (digits[2] < 0) digits[2] = digits[1] > maximum_default ? digits[1] : maximum_default;
    if (digits[2] < digits[1]) return js_throw_range_error("Invalid fraction digit range");
    for (int digit : digits) JS_RETURN_IF_ERROR(js_array_push(record.get(), (Item){.item = i2it(digit)}));
    if (compact && get_type_id(options.get()) != LMD_TYPE_UNDEFINED) {
        const char* significant[] = {"minimumSignificantDigits", "maximumSignificantDigits"};
        for (const char* name : significant) {
            value.set(js_get_key_cstr(options.get(), name)); JS_RETURN_IF_ERROR(value.get());
            if (get_type_id(value.get()) != LMD_TYPE_UNDEFINED)
                return js_throw_range_error("Explicit significant-digit precision is not supported");
        }
    }
    value.set(get_type_id(options.get()) == LMD_TYPE_UNDEFINED ? make_js_undefined() : js_get_key_cstr(options.get(), "trailingZeroDisplay"));
    JS_RETURN_IF_ERROR(value.get());
    bool strip = false;
    if (get_type_id(value.get()) != LMD_TYPE_UNDEFINED) {
        value.set(js_to_string(value.get())); JS_RETURN_IF_ERROR(value.get());
        strip = js_string_equals(value.get(), "stripIfInteger");
        if (!strip && !js_string_equals(value.get(), "auto")) return js_throw_range_error("Invalid trailingZeroDisplay");
    }
    js_array_push(record.get(), (Item){.item = b2it(strip)});
    js_array_push(record.get(), make_js_undefined());
    bool compact_default = compact && !fraction_options;
    if (compact_default) js_elements_set_int(record.get(), JS_INTL_NUMBER_MAX_FRACTION, (Item){.item = i2it(0)});
    const bool flags[] = {percent, compact, long_compact, compact_default};
    for (bool flag : flags) JS_RETURN_IF_ERROR(js_array_push(record.get(), (Item){.item = b2it(flag)}));
    JS_RETURN_IF_ERROR(js_array_push(record.get(), style == JS_INTL_CURRENCY ? currency.get() : make_js_undefined()));
    JS_RETURN_IF_ERROR(js_array_push(record.get(), (Item){.item = i2it(currency_display)}));
    JS_RETURN_IF_ERROR(js_array_push(record.get(), (Item){.item = i2it(currency_sign)}));
    value.set(js_private_key_for_class(constructor.get(), js_name_item("#IntlNumberFormat")));
    JS_RETURN_IF_ERROR(value.get());
    result.set(js_native_private_array_object(JS_CLASS_INTL_NUMBER_FORMAT, value.get(), record.get(), ItemNull));
    JS_RETURN_IF_ERROR(result.get());
    result.set(js_apply_constructed_default_prototype(result.get(), target.get(), JS_CLASS_INTL_NUMBER_FORMAT));
    if (result_home) *result_home = result.get().item;
    return result.get();
}

static Item js_intl_number_format_call_body(Item callee, Item /*this_value*/,
        Item* args, int argc, uint64_t* result_home) {
    // Intl.NumberFormat() is specified to initialize a formatter as well.
    return js_intl_number_format_construct_body(callee, args, argc, callee,
        result_home);
}

static Item js_intl_date_time_format_format(Item /*this_value*/, Item* args,
        int argc) {
    Item value = argc > 0 && args ? args[0] : make_js_undefined();
    return js_to_string(value);
}

static Item js_intl_date_time_format_format_get(Item /*this_value*/, Item* /*args*/,
        int /*argc*/) {
    // Intl.DateTimeFormat.prototype.format is an accessor whose return value
    // remains callable after bundles cache its getter and invoke it with .call().
    return js_new_native_this_span_function(js_intl_date_time_format_format);
}

static Item js_intl_date_time_format_format_range(Item /*this_value*/, Item* args,
        int argc) {
    RootFrame roots(2);
    Rooted<Item> start_root(roots,
        argc > 0 && args ? args[0] : make_js_undefined());
    Rooted<Item> end_root(roots,
        argc > 1 && args ? args[1] : make_js_undefined());
    start_root.set(js_to_string(start_root.get()));
    if (item_is_error(start_root.get())) return start_root.get();
    end_root.set(js_to_string(end_root.get()));
    if (item_is_error(end_root.get())) return end_root.get();
    String* start = it2s(start_root.get());
    String* end = it2s(end_root.get());
    if (!start || !end) return make_js_undefined();
    StrBuf* output = strbuf_new_cap((size_t)start->len + (size_t)end->len + 3);
    if (!output) return ItemError;
    strbuf_append_str_n(output, start->chars, start->len);
    strbuf_append_str(output, " – ");
    strbuf_append_str_n(output, end->chars, end->len);
    return js_strbuf_take_item(output);
}

static Item js_intl_date_time_format_to_parts(Item /*this_value*/, Item* args,
        int argc) {
    RootFrame roots(3);
    Rooted<Item> value_root(roots,
        argc > 0 && args ? args[0] : make_js_undefined());
    Rooted<Item> part_root(roots, js_new_object());
    Rooted<Item> result_root(roots, js_array_new(0));
    Item format_arg = value_root.get();
    value_root.set(js_intl_date_time_format_format(ItemNull, &format_arg, 1));
    if (item_is_error(value_root.get())) return value_root.get();
    js_set_key_cstr(part_root.get(), "type", js_name_item("literal", 7));
    js_set_key_cstr(part_root.get(), "value", value_root.get());
    Item pushed = js_array_push(result_root.get(), part_root.get());
    return item_is_error(pushed) ? pushed : result_root.get();
}

static Item js_intl_date_time_format_range_to_parts(Item /*this_value*/, Item* args,
        int argc) {
    RootFrame roots(3);
    Rooted<Item> value_root(roots, js_intl_date_time_format_format_range(
        ItemNull, args, argc));
    Rooted<Item> part_root(roots, js_new_object());
    Rooted<Item> result_root(roots, js_array_new(0));
    if (item_is_error(value_root.get())) return value_root.get();
    js_set_key_cstr(part_root.get(), "type", js_name_item("literal", 7));
    js_set_key_cstr(part_root.get(), "value", value_root.get());
    Item pushed = js_array_push(result_root.get(), part_root.get());
    return item_is_error(pushed) ? pushed : result_root.get();
}

static Item js_intl_date_time_format_resolved_options(Item /*this_value*/,
        Item* /*args*/, int /*argc*/) {
    RootFrame roots(1);
    Rooted<Item> options_root(roots, js_new_object());
    js_set_key_cstr(options_root.get(), "locale", js_name_item("en", 2));
    js_set_key_cstr(options_root.get(), "calendar", js_name_item("gregory", 7));
    js_set_key_cstr(options_root.get(), "numberingSystem", js_name_item("latn", 4));
    js_set_key_cstr(options_root.get(), "timeZone", js_name_item("UTC", 3));
    js_set_key_cstr(options_root.get(), "hour12", (Item){.item = ITEM_FALSE});
    return options_root.get();
}

static Item js_intl_date_time_format_construct_body(Item /*callee*/, Item* /*args*/,
        int /*argc*/, Item new_target, uint64_t* result_home) {
    return js_intl_construct_plain_object(new_target, result_home);
}

static Item js_intl_date_time_format_call_body(Item callee, Item /*this_value*/,
        Item* args, int argc, uint64_t* result_home) {
    return js_intl_date_time_format_construct_body(callee, args, argc, callee,
        result_home);
}


static int js_intl_collator_compare_strings(const String* left,
        const String* right) {
    int64_t left_index = 0;
    int64_t right_index = 0;
    int64_t left_length = left ? left->len : 0;
    int64_t right_length = right ? right->len : 0;
    while (left_index < left_length && right_index < right_length) {
        unsigned char left_byte = (unsigned char)left->chars[left_index];
        unsigned char right_byte = (unsigned char)right->chars[right_index];
        if (left_byte >= '0' && left_byte <= '9' &&
                right_byte >= '0' && right_byte <= '9') {
            int64_t left_run_start = left_index;
            int64_t right_run_start = right_index;
            while (left_index < left_length && left->chars[left_index] >= '0' &&
                    left->chars[left_index] <= '9') left_index++;
            while (right_index < right_length && right->chars[right_index] >= '0' &&
                    right->chars[right_index] <= '9') right_index++;
            int64_t left_significant = left_run_start;
            int64_t right_significant = right_run_start;
            while (left_significant < left_index &&
                    left->chars[left_significant] == '0') left_significant++;
            while (right_significant < right_index &&
                    right->chars[right_significant] == '0') right_significant++;
            int64_t left_digits = left_index - left_significant;
            int64_t right_digits = right_index - right_significant;
            if (left_digits != right_digits) return left_digits < right_digits ? -1 : 1;
            for (int64_t index = 0; index < left_digits; index++) {
                unsigned char left_digit = (unsigned char)left->chars[left_significant + index];
                unsigned char right_digit = (unsigned char)right->chars[right_significant + index];
                if (left_digit != right_digit) return left_digit < right_digit ? -1 : 1;
            }
            if (left_index - left_run_start != right_index - right_run_start) {
                return left_index - left_run_start < right_index - right_run_start ? -1 : 1;
            }
            continue;
        }
        left_byte = js_intl_ascii_case(left_byte);
        right_byte = js_intl_ascii_case(right_byte);
        if (left_byte != right_byte) return left_byte < right_byte ? -1 : 1;
        left_index++;
        right_index++;
    }
    if (left_index == left_length && right_index == right_length) return 0;
    return left_index == left_length ? -1 : 1;
}

static Item js_intl_collator_compare(Item /*this_value*/, Item* args, int argc) {
    RootFrame roots(2);
    Rooted<Item> left_root(roots, argc > 0 && args ? args[0] : make_js_undefined());
    Rooted<Item> right_root(roots, argc > 1 && args ? args[1] : make_js_undefined());
    Item left_string = js_to_string(left_root.get());
    if (item_is_error(left_string)) return left_string;
    left_root.set(left_string);
    Item right_string = js_to_string(right_root.get());
    if (item_is_error(right_string)) return right_string;
    right_root.set(right_string);
    return (Item){.item = i2it((int64_t)js_intl_collator_compare_strings(
        it2s(left_root.get()), it2s(right_root.get())))};
}

static Item js_intl_collator_construct_body(Item /*callee*/, Item* /*args*/,
        int /*argc*/, Item new_target, uint64_t* result_home) {
    return js_intl_construct_plain_object(new_target, result_home);
}

static Item js_intl_collator_call_body(Item callee, Item /*this_value*/,
        Item* args, int argc, uint64_t* result_home) {
    return js_intl_collator_construct_body(callee, args, argc, callee, result_home);
}

struct JsIntlLanguageDisplayName {
    const char* code;
    const char* name;
};

static Item js_intl_display_names_of(Item /*this_value*/, Item* args, int argc) {
    Item code = argc > 0 && args ? args[0] : make_js_undefined();
    Item code_text = js_to_string(code);
    if (item_is_error(code_text)) return code_text;
    String* value = it2s(code_text);
    if (!value) return code_text;

    // The compact runtime has no CLDR database. Preserve unknown BCP 47 codes
    // while supplying English names for the language set used by browser UIs.
    static const JsIntlLanguageDisplayName names[] = {
        {"ar", "Arabic"}, {"cs", "Czech"}, {"da", "Danish"},
        {"de", "German"}, {"en", "English"}, {"es", "Spanish"},
        {"fi", "Finnish"}, {"fr", "French"}, {"he", "Hebrew"},
        {"hi", "Hindi"}, {"it", "Italian"}, {"ja", "Japanese"},
        {"ko", "Korean"}, {"nl", "Dutch"}, {"no", "Norwegian"},
        {"pl", "Polish"}, {"pt", "Portuguese"}, {"ru", "Russian"},
        {"sv", "Swedish"}, {"tr", "Turkish"}, {"uk", "Ukrainian"},
        {"zh", "Chinese"},
    };
    for (size_t index = 0; index < sizeof(names) / sizeof(names[0]); index++) {
        size_t code_len = strlen(names[index].code);
        if (value->len != code_len) continue;
        bool matches = true;
        for (size_t byte = 0; byte < code_len; byte++) {
            if (js_intl_ascii_case((unsigned char)value->chars[byte]) !=
                    (unsigned char)names[index].code[byte]) {
                matches = false;
                break;
            }
        }
        if (matches) return js_name_item(names[index].name, strlen(names[index].name));
    }
    return code_text;
}

static Item js_intl_display_names_construct_body(Item /*callee*/, Item* /*args*/,
        int /*argc*/, Item new_target, uint64_t* result_home) {
    return js_intl_construct_plain_object(new_target, result_home);
}

static inline bool js_intl_segmenter_is_word_byte(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return true;
    if (c >= 'a' && c <= 'z') return true;
    if (c >= '0' && c <= '9') return true;
    if (c == '_') return true;
    if (c >= 0x80) return true;  // UTF-8 continuation / lead byte
    return false;
}

extern "C" Item js_intl_segmenter_segment(Item text_item) {
    Item arr_item = js_array_new(0);
    if (get_type_id(text_item) != LMD_TYPE_STRING) {
        return arr_item;
    }
    String* s = it2s(text_item);
    if (!s || s->len == 0) return arr_item;

    Item idx_key    = js_name_item("index");
    Item seg_key    = js_name_item("segment");
    Item wordy_key  = js_name_item("isWordLike");

    int i = 0;
    while (i < (int)s->len) {
        unsigned char lead = (unsigned char)s->chars[i];
        bool is_word = js_intl_segmenter_is_word_byte(lead);
        int j = i + 1;
        while (j < (int)s->len) {
            unsigned char c = (unsigned char)s->chars[j];
            if (js_intl_segmenter_is_word_byte(c) != is_word) break;
            j++;
        }
        Item entry = js_new_object();
        js_set_key_default(entry, idx_key, (Item){.item = i2it((int64_t)i)});
        char* seg = pool_dup_n(js_input->pool, s->chars + i, j - i);
        js_set_key_default(entry, seg_key, js_name_item(seg, (size_t)(j - i)));
        js_set_key_default(entry, wordy_key, (Item){.item = b2it(is_word ? 1 : 0)});
        js_array_push(arr_item, entry);
        i = j;
    }
    return arr_item;
}

extern "C" Item js_intl_segmenter_new(Item /*locale*/, Item /*opts*/) {
    // The spec ties .segment() to the constructor's granularity; we only
    // implement word granularity, so the option is intentionally ignored.
    return js_new_object();
}

static Item js_intl_segmenter_construct_body(Item callee, Item* args, int argc,
        Item new_target, uint64_t* result_home) {
    (void)result_home;
    Item locale = argc > 0 && args ? args[0] : make_js_undefined();
    Item options = argc > 1 && args ? args[1] : make_js_undefined();
    JS_ROOTS(roots, target_root, new_target, result_root, js_intl_segmenter_new(locale, options));
    return js_apply_constructed_default_prototype(result_root.get(),
        target_root.get(), JS_CLASS_OBJECT);
}

#define js_intl_object (*js_realm_slot(&js_runtime_state.realm_slots, \
    JS_REALM_SLOT_INTL_OBJECT))

extern "C" Item js_get_intl_object_value() {
    if (!js_namespace_cache_is_empty(js_intl_object)) return js_intl_object;
    js_realm_intrinsic_slots_ensure_roots();
    RootFrame roots(23);
    Rooted<Item> intl_root(roots, js_object_create(ItemNull));
    Rooted<Item> segmenter_ctor_root(roots,
        js_new_native_body_constructor(js_intrinsic_ctor_requires_new_call_body,
            js_intl_segmenter_construct_body, 0));
    Rooted<Item> segmenter_proto_root(roots, js_new_object());
    Rooted<Item> segmenter_method_root(roots,
        js_new_native_function(js_intl_segmenter_segment));
    Rooted<Item> number_format_ctor_root(roots,
        js_new_native_body_constructor(js_intl_number_format_call_body,
            js_intl_number_format_construct_body, 0));
    Rooted<Item> number_format_proto_root(roots, js_new_object());
    Rooted<Item> number_format_method_root(roots,
        js_new_native_this_span_function(js_intl_number_format_format));
    Rooted<Item> supported_locales_root(roots,
        js_new_native_span_function(js_intl_supported_locales_of));
    Rooted<Item> collator_ctor_root(roots,
        js_new_native_body_constructor(js_intl_collator_call_body,
            js_intl_collator_construct_body, 0));
    Rooted<Item> collator_proto_root(roots, js_new_object());
    Rooted<Item> collator_method_root(roots,
        js_new_native_this_span_function(js_intl_collator_compare));
    Rooted<Item> display_names_ctor_root(roots,
        js_new_native_body_constructor(js_intrinsic_ctor_requires_new_call_body,
            js_intl_display_names_construct_body, 0));
    Rooted<Item> display_names_proto_root(roots, js_new_object());
    Rooted<Item> display_names_method_root(roots,
        js_new_native_this_span_function(js_intl_display_names_of));
    Rooted<Item> date_time_format_ctor_root(roots,
        js_new_native_body_constructor(js_intl_date_time_format_call_body,
            js_intl_date_time_format_construct_body, 0));
    Rooted<Item> date_time_format_proto_root(roots, js_new_object());
    Rooted<Item> date_time_format_get_root(roots,
        js_new_native_this_span_function(js_intl_date_time_format_format_get));
    Rooted<Item> date_time_format_range_root(roots,
        js_new_native_this_span_function(js_intl_date_time_format_format_range));
    Rooted<Item> date_time_format_parts_root(roots,
        js_new_native_this_span_function(js_intl_date_time_format_to_parts));
    Rooted<Item> date_time_format_range_parts_root(roots,
        js_new_native_this_span_function(js_intl_date_time_format_range_to_parts));
    Rooted<Item> date_time_format_options_root(roots,
        js_new_native_this_span_function(js_intl_date_time_format_resolved_options));
    js_set_function_name(segmenter_ctor_root.get(), js_name_item("Segmenter"));
    js_set_key_cstr(segmenter_proto_root.get(), "constructor", segmenter_ctor_root.get());
    js_set_key_cstr(segmenter_proto_root.get(), "segment", segmenter_method_root.get());
    // D7.2.2: Intl.Segmenter owns [[Construct]] and a shared prototype;
    // publishing it as a native function erased that capability after Tune4.
    js_initialize_native_constructor_prototype(segmenter_ctor_root.get(),
        segmenter_proto_root.get());
    js_set_function_name(number_format_ctor_root.get(), js_name_item("NumberFormat"));
    js_set_key_cstr(number_format_proto_root.get(), "constructor",
        number_format_ctor_root.get());
    JS_RETURN_IF_ERROR(js_define_accessor_partial(number_format_proto_root.get(), js_name_item("format"),
        number_format_method_root.get(), 0, JSPD_NON_ENUMERABLE));
    Rooted<Item> number_parts(roots, js_new_native_this_span_function(js_intl_number_format_parts));
    Rooted<Item> number_options(roots, js_new_native_this_span_function(js_intl_number_format_options));
    js_set_key_cstr(number_format_proto_root.get(), "formatToParts", number_parts.get());
    js_mark_non_enumerable(number_format_proto_root.get(), js_name_item("formatToParts"));
    js_set_key_cstr(number_format_proto_root.get(), "resolvedOptions", number_options.get());
    js_mark_non_enumerable(number_format_proto_root.get(), js_name_item("resolvedOptions"));
    js_initialize_native_constructor_prototype(number_format_ctor_root.get(),
        number_format_proto_root.get());
    js_set_key_cstr(number_format_ctor_root.get(), "supportedLocalesOf",
        supported_locales_root.get());
    js_set_function_name(collator_ctor_root.get(), js_name_item("Collator"));
    js_set_key_cstr(collator_proto_root.get(), "constructor", collator_ctor_root.get());
    js_set_key_cstr(collator_proto_root.get(), "compare", collator_method_root.get());
    js_initialize_native_constructor_prototype(collator_ctor_root.get(),
        collator_proto_root.get());
    js_set_key_cstr(collator_ctor_root.get(), "supportedLocalesOf",
        supported_locales_root.get());
    js_set_function_name(display_names_ctor_root.get(), js_name_item("DisplayNames"));
    js_set_key_cstr(display_names_proto_root.get(), "constructor",
        display_names_ctor_root.get());
    js_set_key_cstr(display_names_proto_root.get(), "of", display_names_method_root.get());
    js_initialize_native_constructor_prototype(display_names_ctor_root.get(),
        display_names_proto_root.get());
    js_set_key_cstr(display_names_ctor_root.get(), "supportedLocalesOf",
        supported_locales_root.get());
    js_set_function_name(date_time_format_ctor_root.get(), js_name_item("DateTimeFormat"));
    js_set_key_cstr(date_time_format_proto_root.get(), "constructor",
        date_time_format_ctor_root.get());
    Item format_accessor = js_define_accessor_partial(date_time_format_proto_root.get(),
        js_name_item("format", 6), date_time_format_get_root.get(), 0,
        JSPD_NON_ENUMERABLE);
    if (item_is_error(format_accessor)) return format_accessor;
    js_set_key_cstr(date_time_format_proto_root.get(), "formatRange",
        date_time_format_range_root.get());
    js_set_key_cstr(date_time_format_proto_root.get(), "formatToParts",
        date_time_format_parts_root.get());
    js_set_key_cstr(date_time_format_proto_root.get(), "formatRangeToParts",
        date_time_format_range_parts_root.get());
    js_set_key_cstr(date_time_format_proto_root.get(), "resolvedOptions",
        date_time_format_options_root.get());
    js_initialize_native_constructor_prototype(date_time_format_ctor_root.get(),
        date_time_format_proto_root.get());
    js_set_key_cstr(date_time_format_ctor_root.get(), "supportedLocalesOf",
        supported_locales_root.get());
    js_intl_object = intl_root.get();
    JS_RETURN_IF_ERROR(js_intl_locale_install(intl_root.get()));
    JS_RETURN_IF_ERROR(js_intl_plural_rules_install(intl_root.get()));
    JS_RETURN_IF_ERROR(js_intl_list_format_install(intl_root.get()));
    js_set_key_cstr(intl_root.get(), "Segmenter", segmenter_ctor_root.get());
    js_set_key_cstr(intl_root.get(), "NumberFormat", number_format_ctor_root.get());
    js_set_key_cstr(intl_root.get(), "Collator", collator_ctor_root.get());
    js_set_key_cstr(intl_root.get(), "DisplayNames", display_names_ctor_root.get());
    js_set_key_cstr(intl_root.get(), "DateTimeFormat", date_time_format_ctor_root.get());
    js_namespace_set_to_string_tag(intl_root.get(), "Intl", 4);
    return intl_root.get();
}
