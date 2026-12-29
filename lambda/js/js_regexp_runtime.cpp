#include "js_host_hooks.h"
#include "js_runtime_internal.hpp"
#include "js_builtin_ops.hpp"
#include "js_state_guards.h"
#include "js_object_meta.h"
#include "js_exec_profile.h"
#include "lambda/core/js_well_known_names.h"
#include "../runtime/lambda-root-frame.hpp"
#include "../runtime/heap_api.h"
#include "../runtime/gc/gc_heap.h"
#include "lib/ownership.hpp"
#include "lib/memtrack.h"
#include "lib/alloca.h"
#include "lib/hash.h"
#include "lib/mem_grow.hpp"
#include "js_regex_generated_properties.h"
#include "js_regex_router_scanner.h"
#include "lib/re2_glue.hpp"

struct JsRegexData;
static JsRegexData* js_get_regex_data(Item obj);
static Item js_string_matchall_get_flags(Item rx);

static String* js_regexp_last_match_string_at(JsRegexpLastMatch* state, int slot) {
    if (slot < 0 || slot >= (int)root_vector_count(&state->values)) {
        return NULL;
    }
    Item value = *root_vector_at(&state->values, slot);
    return get_type_id(value) == LMD_TYPE_STRING ? it2s(value) : NULL;
}

const char* js_regexp_legacy_name(int index) {
    static const char* names[] = {"input", "$_", "lastMatch", "$&", "lastParen", "$+",
        "leftContext", "$`", "rightContext", "$'", "$1", "$2", "$3", "$4", "$5", "$6", "$7", "$8", "$9"};
    return index >= 0 && index < (int)(sizeof(names) / sizeof(*names)) ? names[index] : NULL;
}
Item js_regexp_install_legacy_properties(Item constructor) {
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> owner(roots, constructor), getter(roots, ItemNull), key(roots, ItemNull);
    for (int i = 0; js_regexp_legacy_name(i); i++) {
        Item* environment = js_alloc_env1(owner.get());
        if (!environment) return ItemError;
        getter.set(js_new_native_payload_function(
            [](Item callee, Item receiver, Item*, int, uint64_t*) -> Item {
                JsFunction* function = (JsFunction*)callee.function;
                if (receiver.item != function->env[0].item)
                    return js_throw_type_error("RegExp legacy getter called on incompatible receiver");
                const char* name = js_regexp_legacy_name((int)js_fn_native(function)->target.bits);
                Item value = ItemEmptyString;
                js_regexp_legacy_get(&js_regexp_last_match, name, strlen(name), &value);
                return value;
            }, i, 0, environment, 1));
        if (item_is_error(getter.get())) return getter.get();
        key.set(js_name_item(js_regexp_legacy_name(i)));
        js_set_function_name(getter.get(), key.get());
        // real descriptors keep Get, reflection and deletion consistent across execution entries.
        js_install_native_accessor(owner.get(), key.get(), getter.get(), ItemNull, JSPD_NON_ENUMERABLE);
    }
    return ItemNull;
}
bool js_regexp_legacy_get(JsRegexpLastMatch* state, const char* name, int length, Item* out) {
    if (length == 2 && name[0] == '$' &&
        name[1] >= '1' && name[1] <= '9') {
        int gi = name[1] - '1'; // $1 → index 0
        String* gs = js_regexp_last_match_string_at(state, gi + 2);
        *out = gs ? (Item){.item = s2it(gs)} : (Item){.item = s2it(heap_create_name("", 0))}; return true;
    }
    if ((length == 5 && strncmp(name, "input", 5) == 0) ||
        (length == 2 && strncmp(name, "$_", 2) == 0)) {
        String* s = js_regexp_last_match_string_at(state, 0);
        *out = s ? (Item){.item = s2it(s)} : (Item){.item = s2it(heap_create_name("", 0))}; return true;
    }
    if ((length == 9 && strncmp(name, "lastMatch", 9) == 0) ||
        (length == 2 && strncmp(name, "$&", 2) == 0)) {
        String* s = js_regexp_last_match_string_at(state, 1);
        *out = s ? (Item){.item = s2it(s)} : (Item){.item = s2it(heap_create_name("", 0))}; return true;
    }
    if ((length == 9 && strncmp(name, "lastParen", 9) == 0) ||
        (length == 2 && strncmp(name, "$+", 2) == 0)) {
        int gc = state->group_count;
        String* s = gc > 0
            ? js_regexp_last_match_string_at(state, gc + 1) : NULL;
        *out = s ? (Item){.item = s2it(s)} : (Item){.item = s2it(heap_create_name("", 0))}; return true;
    }
    if ((length == 11 && strncmp(name, "leftContext", 11) == 0) ||
        (length == 2 && strncmp(name, "$`", 2) == 0)) {
        String* inp = js_regexp_last_match_string_at(state, 0);
        if (inp && state->match_start > 0) {
            *out = state->utf16_offsets ? js_str_substring_utf16(Item{.item = s2it(inp)}, 0, state->match_start)
                : Item{.item = s2it(heap_strcpy(inp->chars, state->match_start))}; return true;
        }
        *out = (Item){.item = s2it(heap_create_name("", 0))}; return true;
    }
    if ((length == 12 && strncmp(name, "rightContext", 12) == 0) ||
        (length == 2 && strncmp(name, "$'", 2) == 0)) {
        String* inp = js_regexp_last_match_string_at(state, 0);
        if (inp && state->utf16_offsets) {
            *out = js_str_substring_utf16(Item{.item = s2it(inp)}, state->match_end,
                js_string_utf16_length(inp)); return true;
        }
        if (inp && state->match_end < (int)inp->len) {
            *out = (Item){.item = s2it(heap_strcpy(inp->chars + state->match_end,
                (int)inp->len - state->match_end))}; return true;
        }
        *out = (Item){.item = s2it(heap_create_name("", 0))}; return true;
    }
    return false;
}

// =============================================================================
// v11: Regex support — /pattern/flags as Map objects with compiled RE2
// =============================================================================

#include "js_regex_wrapper.h"
#include "js_regexp_compile.h"
#include "js_bt_regex.h"

// both engines publish through the same rooted carrier; offsets belong to the supplied subject.
Item js_regexp_update_last_match_spans(JsRegexpLastMatch* state, Item input,
        const int* starts, const int* ends, int count, bool utf16) {
    if (!state || count < 1 || starts[0] < 0) return ItemNull;
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> source(roots, input), value(roots, ItemNull);
    root_vector_clear(&state->values);
    state->group_count = 0;
    if (!root_vector_push(&state->values, source.get())) return ItemError;
    state->match_start = starts[0]; state->match_end = ends[0];
    state->utf16_offsets = utf16;
    for (int i = 0; i < count; i++) {
        String* text = source.get().get_string();
        value.set(ItemEmptyString);
        if (starts[i] >= 0) {
            if (utf16) value.set(js_str_substring_utf16(source.get(), starts[i], ends[i]));
            else if (starts[i] == 0 && ends[i] == (int)text->len) value.set(source.get());
            else {
                String* piece = heap_strcpy(text->chars + starts[i], ends[i] - starts[i]);
                value.set(piece ? Item{.item = s2it(piece)} : ItemError);
            }
        }
        if (item_is_error(value.get()) || !root_vector_push(&state->values, value.get())) {
            root_vector_clear(&state->values);
            return ItemError;
        }
    }
    state->group_count = count - 1;
    return ItemNull;
}
static void js_regexp_update_last_match(String* input,
        re2::StringPiece* matches, int count) {
    JsRegexScratch<int> offsets(count * 2);
    if (offsets.count != count * 2) return;
    for (int i = 0; i < count; i++) {
        offsets.slots[i] = matches[i].data() ? (int)(matches[i].data() - input->chars) : -1;
        offsets.slots[count + i] = offsets.slots[i] + matches[i].size();
    }
    Item status = js_regexp_update_last_match_spans(&js_regexp_last_match,
        Item{.item = s2it(input)}, offsets.slots, offsets.slots + count, count, false);
    if (item_is_error(status)) log_error("js-regexp: cannot record legacy match state");
}

static void js_regexp_update_last_match_span(String* input, int start,
        int length) {
    if (!input || start < 0) return;
    re2::StringPiece match(input->chars + start, length);
    js_regexp_update_last_match(input, &match, 1);
}

// One alias row keeps the RE2 spelling and public ECMAScript spelling of a
// named capture together. They are one mapping fact, not four parallel arrays.
struct JsRegexNameAlias {
    char* re2_name = NULL;
    int re2_len = 0;
    char* js_name = NULL;
    int js_len = 0;
};

struct JsRegexData {
    re2::RE2* re2;            // compiled regex without assertions
    JsBtRegex* bt;            // spec backtracking matcher for assertions and backrefs
    const char* literal_pattern; // simple literal pattern handled without RE2
    int literal_pattern_len;
    int special_property_kind; // +/-: fast Unicode property-repeat kind
    int han_all_kind;          // +/-: immutable ^\\p{Script=Han}+$ classifier
    JsRegexSimpleClass simple_class;
    JsRegexNameAlias* named_aliases;
    int named_alias_count;
    bool global;              // 'g' flag
    bool ignore_case;         // 'i' flag
    bool multiline;           // 'm' flag
    bool sticky;              // 'y' flag (v46)
    bool has_indices;         // 'd' flag
    bool unicode;             // 'u' or 'v' flag: indices are reported as UTF-16 code units
    bool needs_utf16_subject; // legacy surrogate escapes match UTF-16 code units
    bool literal_fast;
    bool cache_owned;         // compile cache retains native matcher lifetime
    bool re2_permanent_owned; // permanent cache retains a shared direct matcher
};

struct JsRegexCacheEntry;
static bool js_regex_cache_owns_data(const JsRegexData* rd);

struct JsRegExpMapCarrier {
    Map base;
    JsRegexData* payload;
    // original spellings belong to this carrier, independent of shared compiled payloads.
    const char* original_source;
    const char* original_flags;
    int original_source_len;
    int original_flags_len;
    uint32_t virtual_property_overrides;
};

static bool js_regex_permanent_cache_contains_re2(re2::RE2* re);
static int js_regex_han_all_kind_from_pattern(const char* pattern,
    int pattern_len, const char* flags, int flags_len);

static uint32_t js_regexp_virtual_property_bit(const char* name, int name_len) {
    if (!name) return 0;
    if (name_len == 6 && strncmp(name, "source", 6) == 0) return 1u << 0;
    if (name_len == 5 && strncmp(name, "flags", 5) == 0) return 1u << 1;
    if (name_len == 6 && strncmp(name, "global", 6) == 0) return 1u << 2;
    if (name_len == 10 && strncmp(name, "ignoreCase", 10) == 0) return 1u << 3;
    if (name_len == 9 && strncmp(name, "multiline", 9) == 0) return 1u << 4;
    if (name_len == 6 && strncmp(name, "dotAll", 6) == 0) return 1u << 5;
    if (name_len == 7 && strncmp(name, "unicode", 7) == 0) return 1u << 6;
    if (name_len == 11 && strncmp(name, "unicodeSets", 11) == 0) return 1u << 7;
    if (name_len == 6 && strncmp(name, "sticky", 6) == 0) return 1u << 8;
    return 0;
}

extern "C" bool js_regexp_virtual_property_is_overridden(Item regex,
        const char* name, int name_len) {
    if (get_type_id(regex) != LMD_TYPE_MAP || !regex.map ||
            js_class_id(regex) != JS_CLASS_REGEXP) return false;
    uint32_t bit = js_regexp_virtual_property_bit(name, name_len);
    return bit != 0 && ((((JsRegExpMapCarrier*)regex.map)->virtual_property_overrides & bit) != 0);
}

extern "C" void js_regexp_mark_virtual_property_overridden(Item regex,
        const char* name, int name_len) {
    if (get_type_id(regex) != LMD_TYPE_MAP || !regex.map ||
            js_class_id(regex) != JS_CLASS_REGEXP) return;
    uint32_t bit = js_regexp_virtual_property_bit(name, name_len);
    if (bit) ((JsRegExpMapCarrier*)regex.map)->virtual_property_overrides |= bit;
}

static JsRegexData* js_regex_data_from_map(Map* map) {
    if (!map || map->map_kind != MAP_KIND_REGEXP ||
            js_class_id((Item){.map = map}) != JS_CLASS_REGEXP) return NULL;
    return ((JsRegExpMapCarrier*)map)->payload;
}

static void js_regexp_transfer_payload(Item destination, Item source) {
    if (get_type_id(destination) != LMD_TYPE_MAP ||
            get_type_id(source) != LMD_TYPE_MAP) return;
    JsRegExpMapCarrier* dst = (JsRegExpMapCarrier*)destination.map;
    JsRegExpMapCarrier* src = (JsRegExpMapCarrier*)source.map;
    // the rooted temporary becomes the old payload's carrier; its existing finalizer respects cache ownership.
    JsRegexData* previous_payload = dst->payload;
    const char* previous_source = dst->original_source;
    const char* previous_flags = dst->original_flags;
    int previous_source_len = dst->original_source_len, previous_flags_len = dst->original_flags_len;
    dst->payload = src->payload;
    dst->original_source = src->original_source;
    dst->original_source_len = src->original_source_len;
    dst->original_flags = src->original_flags;
    dst->original_flags_len = src->original_flags_len;
    src->payload = previous_payload;
    src->original_source = previous_source;
    src->original_source_len = previous_source_len;
    src->original_flags = previous_flags;
    src->original_flags_len = previous_flags_len;
    // public overrides belong to each object, independent of replaced matcher state.
}

extern "C" void js_regex_map_heap_destroy(Map* map, gc_native_seen_t* seen_native) {
    // RegExp owns native state only through its dedicated carrier.  Probing a
    // regular Lambda Map through JS class metadata during heap teardown can
    // outlive the script-owned shape that describes it.
    if (!map || map->map_kind != MAP_KIND_REGEXP) return;
    JsRegexData* rd = js_regex_data_from_map(map);
    if (!rd) return;
    // Content-keyed literal reuse lets several GC maps point at one compiled
    // JsRegexData.  The compile cache owns that native payload until its realm
    // reset; finalizing the first dead literal here would leave later literals
    // with a dangling matcher (S#22.2.3.1).
    if (js_regex_cache_owns_data(rd)) return;
    if (gc_native_seen_seen_or_add(seen_native, rd)) return;

    if (rd->re2 && !rd->re2_permanent_owned &&
            !js_regex_permanent_cache_contains_re2(rd->re2)) {
        // Direct RE2 matchers belong to the RegExp payload unless the
        // permanent cache has explicitly transferred that ownership.
        lam::re2_glue_release(rd->re2);
        rd->re2 = nullptr;
    }
}

// Regex compilation cache: avoids re-compiling the same large regex literal in
// loops. Keys use pattern/flag content because evaluated literals may allocate
// fresh GC strings; runtime RegExp strings remain uncached.
struct JsRegexCacheEntry {
    JsRegexData* rd;
    const char* source;          // heap-allocated source string
    int source_len;
    const char* canonical_flags; // heap-allocated canonical flags
    int canonical_flags_len;
    bool dot_all;
    bool has_indices;
    bool has_unicode;
    bool has_unicode_sets;       // Js54: /v flag set
};

typedef std::unordered_map<uint64_t, JsRegexCacheEntry> JsRegexCompileCache;

static JsRegexCompileCache* js_regex_compile_cache_get(bool create) {
    if (!js_active_runtime_state) return NULL;
    JsRegexCompileCache* cache =
        (JsRegexCompileCache*)js_runtime_state.regex_compile_cache;
    if (!cache && create) {
        cache = new JsRegexCompileCache();
        js_runtime_state.regex_compile_cache = cache;
    }
    return cache;
}
JS_FORWARD_STATIC_EXPRESSION(bool, js_regex_cache_owns_data, (const JsRegexData* rd), (rd && rd->cache_owned))

#define g_regex_compile_cache (*js_regex_compile_cache_get(true))
#define g_regex_property_cache_chars (js_runtime_state.operations.regex_property_cache_chars)
#define g_regex_property_cache_len (js_runtime_state.operations.regex_property_cache_len)
#define g_regex_property_cache_mode (js_runtime_state.operations.regex_property_cache_mode)
#define g_regex_property_cache_result (js_runtime_state.operations.regex_property_cache_result)
#define g_regex_instance_shape (js_runtime_state.operations.regex_instance_shape)

static inline uint64_t js_regex_content_hash(const char* pat, int plen,
        const char* flg, int flen);
static const char* js_regex_copy_stable_span(const char* text, int length);

static inline uint64_t js_regex_cache_key(const char* pattern, int pattern_len,
        const char* flags, int flags_len) {
    // Literal operands arrive through fresh GC strings at each evaluation, so
    // pointer identity cannot identify the same AST literal.  Content identity
    // keeps the compiled Unicode matcher reusable across calls and batches.
    return js_regex_content_hash(pattern, pattern_len, flags, flags_len);
}

static bool js_regex_permanent_cache_contains_re2(re2::RE2* re);

static void js_regex_cache_entry_release_native(JsRegexCacheEntry* ce) {
    if (!ce || !ce->rd) return;
    ce->rd->cache_owned = false;
    if (ce->rd->re2 && !ce->rd->re2_permanent_owned &&
            !js_regex_permanent_cache_contains_re2(ce->rd->re2)) {
        // Cache entries own direct matchers too; otherwise the pool can drop
        // the JsRegexData while its RE2 allocation survives every reset.
        lam::re2_glue_release(ce->rd->re2);
        ce->rd->re2 = nullptr;
    }
}

static void js_regex_cache_store(uint64_t key, const JsRegexCacheEntry& entry) {
    JsRegexCompileCache* cache = js_regex_compile_cache_get(true);
    if (!cache) return;
    auto old = cache->find(key);
    if (old != cache->end() && old->second.rd != entry.rd) {
        js_regex_cache_entry_release_native(&old->second);
    }
    (*cache)[key] = entry;
}

void js_regex_cache_reset() {
    JsRegexCompileCache* cache = js_regex_compile_cache_get(false);
    if (cache) for (auto it = cache->begin(); it != cache->end(); ++it) {
        js_regex_cache_entry_release_native(&it->second);
    }
    if (cache) cache->clear();
    g_regex_property_cache_chars = NULL;
    g_regex_property_cache_len = 0;
    g_regex_property_cache_mode = 0;
    g_regex_property_cache_result = false;
    g_regex_instance_shape = NULL;
}
JS_FORWARD_STATIC_EXPRESSION(bool, js_regex_unicode_is_other_category, (utf8proc_category_t cat), (cat == UTF8PROC_CATEGORY_CC || cat == UTF8PROC_CATEGORY_CF || cat == UTF8PROC_CATEGORY_CS || cat == UTF8PROC_CATEGORY_CO || cat == UTF8PROC_CATEGORY_CN))

static std::string js_regex_unicode_category_class(bool unassigned_only, bool negate) {
    static std::string other_class;
    static std::string not_other_class;
    static std::string unassigned_class;
    static std::string not_unassigned_class;
    std::string& cache = unassigned_only
        ? (negate ? not_unassigned_class : unassigned_class)
        : (negate ? not_other_class : other_class);
    if (!cache.empty()) return cache;

    std::string body;
    body.reserve(65536);
    int range_start = -1;
    int range_end = -1;
    for (int cp = 0; cp <= 0x10FFFF; cp++) {
        utf8proc_category_t cat = utf8proc_category((utf8proc_int32_t)cp);
        bool match = unassigned_only
            ? (cat == UTF8PROC_CATEGORY_CN)
            : js_regex_unicode_is_other_category(cat);
        if (match) {
            if (range_start < 0) {
                range_start = cp;
                range_end = cp;
            } else if (cp == range_end + 1) {
                range_end = cp;
            } else {
                char buf[48];
                if (range_start == range_end) {
                    snprintf(buf, sizeof(buf), "\\x{%X}", range_start);
                } else {
                    snprintf(buf, sizeof(buf), "\\x{%X}-\\x{%X}", range_start, range_end);
                }
                body += buf;
                range_start = cp;
                range_end = cp;
            }
        }
    }
    if (range_start >= 0) {
        char buf[48];
        if (range_start == range_end) {
            snprintf(buf, sizeof(buf), "\\x{%X}", range_start);
        } else {
            snprintf(buf, sizeof(buf), "\\x{%X}-\\x{%X}", range_start, range_end);
        }
        body += buf;
    }

    cache.reserve(body.size() + 3);
    cache += negate ? "[^" : "[";
    cache += body;
    cache += "]";
    return cache;
}

static void js_regex_replace_all(std::string& pattern, const char* from, const std::string& to) {
    size_t pos = 0;
    size_t from_len = strlen(from);
    while ((pos = pattern.find(from, pos)) != std::string::npos) {
        pattern.replace(pos, from_len, to);
        pos += to.size();
    }
}
JS_FORWARD_STATIC_EXPRESSION(bool, js_regex_match_property_name, (const char* name, int len, const char* target), ((int)strlen(target) == len && strncmp(name, target, len) == 0))

enum JsRegexSpecialPropertyKind {
    JS_REGEX_PROP_OTHER = 1,
    JS_REGEX_PROP_UNASSIGNED = 2,
    JS_REGEX_PROP_UNKNOWN_SCRIPT = 3,
    JS_REGEX_PROP_DECIMAL_NUMBER = 4,
    JS_REGEX_PROP_OPEN_PUNCTUATION = 5,
    JS_REGEX_PROP_LINE_SEPARATOR = 6,
    JS_REGEX_PROP_MODIFIER_SYMBOL = 7,
    JS_REGEX_PROP_LETTER_NUMBER = 8,
    JS_REGEX_PROP_SPACE_SEPARATOR = 9,
    JS_REGEX_PROP_SEPARATOR = 10,
    JS_REGEX_PROP_FINAL_PUNCTUATION = 11,
    JS_REGEX_PROP_ENCLOSING_MARK = 12,
    JS_REGEX_PROP_PARAGRAPH_SEPARATOR = 13,
    JS_REGEX_PROP_TITLECASE_LETTER = 14,
    JS_REGEX_PROP_ASCII = 15,
    JS_REGEX_PROP_ANY = 16,
    JS_REGEX_PROP_ASCII_DIGIT = 17,
    JS_REGEX_PROP_ASCII_WORD = 18,
    JS_REGEX_PROP_JS_WHITESPACE = 19,
    JS_REGEX_PROP_ASCII_HEX_DIGIT = 20,
    JS_REGEX_PROP_HEX_DIGIT = 21,
    JS_REGEX_PROP_WHITE_SPACE = 22,
    JS_REGEX_PROP_PATTERN_WHITE_SPACE = 23,
    JS_REGEX_PROP_REGIONAL_INDICATOR = 24,
    JS_REGEX_PROP_EMOJI_MODIFIER = 25,
    JS_REGEX_PROP_JOIN_CONTROL = 26,
    JS_REGEX_PROP_IDS_TRINARY_OPERATOR = 27,
    JS_REGEX_PROP_IDS_BINARY_OPERATOR = 28,
    JS_REGEX_PROP_RADICAL = 29,
    JS_REGEX_PROP_BIDI_CONTROL = 30,
    JS_REGEX_PROP_VARIATION_SELECTOR = 31,
    JS_REGEX_PROP_LOGICAL_ORDER_EXCEPTION = 32,
    JS_REGEX_PROP_DEPRECATED = 33,
    JS_REGEX_PROP_LETTER = 34,
    JS_REGEX_PROP_CASED_LETTER = 35,
    JS_REGEX_PROP_UPPERCASE_LETTER = 36,
    JS_REGEX_PROP_LOWERCASE_LETTER = 37,
    JS_REGEX_PROP_MODIFIER_LETTER = 38,
    JS_REGEX_PROP_OTHER_LETTER = 39,
    JS_REGEX_PROP_MARK = 40,
    JS_REGEX_PROP_NONSPACING_MARK = 41,
    JS_REGEX_PROP_SPACING_MARK = 42,
    JS_REGEX_PROP_NUMBER = 43,
    JS_REGEX_PROP_OTHER_NUMBER = 44,
    JS_REGEX_PROP_PUNCTUATION = 45,
    JS_REGEX_PROP_CONNECTOR_PUNCTUATION = 46,
    JS_REGEX_PROP_DASH_PUNCTUATION = 47,
    JS_REGEX_PROP_CLOSE_PUNCTUATION = 48,
    JS_REGEX_PROP_INITIAL_PUNCTUATION = 49,
    JS_REGEX_PROP_OTHER_PUNCTUATION = 50,
    JS_REGEX_PROP_SYMBOL = 51,
    JS_REGEX_PROP_MATH_SYMBOL = 52,
    JS_REGEX_PROP_CURRENCY_SYMBOL = 53,
    JS_REGEX_PROP_OTHER_SYMBOL = 54,
    JS_REGEX_PROP_FORMAT = 55,
    JS_REGEX_PROP_CONTROL = 56,
    JS_REGEX_PROP_SURROGATE = 57,
    JS_REGEX_PROP_PRIVATE_USE = 58,
    JS_REGEX_PROP_BIDI_MIRRORED = 59,
    JS_REGEX_PROP_CASED = 60,
    JS_REGEX_PROP_CHANGES_WHEN_CASEFOLDED = 61,
    JS_REGEX_PROP_CHANGES_WHEN_CASEMAPPED = 62,
    JS_REGEX_PROP_CHANGES_WHEN_LOWERCASED = 63,
    JS_REGEX_PROP_CHANGES_WHEN_TITLECASED = 64,
    JS_REGEX_PROP_CHANGES_WHEN_UPPERCASED = 65,
    JS_REGEX_PROP_DEFAULT_IGNORABLE_CODE_POINT = 66,
    JS_REGEX_PROP_LOWERCASE = 67,
    JS_REGEX_PROP_NONCHARACTER_CODE_POINT = 68,
    JS_REGEX_PROP_UPPERCASE = 69,
    JS_REGEX_PROP_ASSIGNED = 70,
    JS_REGEX_PROP_IDENTIFIER_START = 71,
    JS_REGEX_PROP_IDENTIFIER_CONTINUE = 72,
    JS_REGEX_PROP_SCRIPT_BASE = 100,
};

#define JS_REGEX_PROP_SEARCH_MODE 10000

static bool js_regexp_is_han_cp(uint32_t cp);

static bool js_regex_match_gc_alias(const char* name, int len, const char* long_name,
                                    const char* short_name, const char* loose_name) {
    char buf[96];
    int n = snprintf(buf, sizeof(buf), "General_Category=%s", long_name);
    if (n > 0 && n < (int)sizeof(buf) && js_regex_match_property_name(name, len, buf)) return true;
    n = snprintf(buf, sizeof(buf), "gc=%s", long_name);
    if (n > 0 && n < (int)sizeof(buf) && js_regex_match_property_name(name, len, buf)) return true;
    n = snprintf(buf, sizeof(buf), "General_Category=%s", short_name);
    if (n > 0 && n < (int)sizeof(buf) && js_regex_match_property_name(name, len, buf)) return true;
    n = snprintf(buf, sizeof(buf), "gc=%s", short_name);
    if (n > 0 && n < (int)sizeof(buf) && js_regex_match_property_name(name, len, buf)) return true;
    if (js_regex_match_property_name(name, len, long_name)) return true;
    if (js_regex_match_property_name(name, len, short_name)) return true;
    return loose_name && js_regex_match_property_name(name, len, loose_name);
}

static bool js_regex_match_script_alias(const char* name, int len, const char* canonical,
                                        const char* alias) {
    char buf[96];
    const char* values[2] = { canonical, alias };
    for (int i = 0; i < 2; i++) {
        const char* value = values[i];
        if (!value) continue;
        int n = snprintf(buf, sizeof(buf), "Script=%s", value);
        if (n > 0 && n < (int)sizeof(buf) && js_regex_match_property_name(name, len, buf)) return true;
        n = snprintf(buf, sizeof(buf), "sc=%s", value);
        if (n > 0 && n < (int)sizeof(buf) && js_regex_match_property_name(name, len, buf)) return true;
        n = snprintf(buf, sizeof(buf), "Script_Extensions=%s", value);
        if (n > 0 && n < (int)sizeof(buf) && js_regex_match_property_name(name, len, buf)) return true;
        n = snprintf(buf, sizeof(buf), "scx=%s", value);
        if (n > 0 && n < (int)sizeof(buf) && js_regex_match_property_name(name, len, buf)) return true;
        if (js_regex_match_property_name(name, len, value)) return true;
    }
    return false;
}

static bool js_regex_match_script_extension_alias(const char* name, int len, const char* canonical,
                                                  const char* alias) {
    char buf[96];
    const char* values[2] = { canonical, alias };
    for (int i = 0; i < 2; i++) {
        const char* value = values[i];
        if (!value) continue;
        int n = snprintf(buf, sizeof(buf), "Script_Extensions=%s", value);
        if (n > 0 && n < (int)sizeof(buf) && js_regex_match_property_name(name, len, buf)) return true;
        n = snprintf(buf, sizeof(buf), "scx=%s", value);
        if (n > 0 && n < (int)sizeof(buf) && js_regex_match_property_name(name, len, buf)) return true;
    }
    return false;
}

static int js_regex_property_kind_from_name(const char* name, int name_len) {
    if (js_regex_match_property_name(name, name_len, "ASCII")) return JS_REGEX_PROP_ASCII;
    if (js_regex_match_property_name(name, name_len, "Any")) return JS_REGEX_PROP_ANY;
    if (js_regex_match_property_name(name, name_len, "ASCII_Hex_Digit") ||
        js_regex_match_property_name(name, name_len, "AHex")) return JS_REGEX_PROP_ASCII_HEX_DIGIT;
    if (js_regex_match_property_name(name, name_len, "Hex_Digit") ||
        js_regex_match_property_name(name, name_len, "Hex")) return JS_REGEX_PROP_HEX_DIGIT;
    if (js_regex_match_property_name(name, name_len, "White_Space") ||
        js_regex_match_property_name(name, name_len, "space")) return JS_REGEX_PROP_WHITE_SPACE;
    if (js_regex_match_property_name(name, name_len, "Pattern_White_Space") ||
        js_regex_match_property_name(name, name_len, "Pat_WS")) return JS_REGEX_PROP_PATTERN_WHITE_SPACE;

    int generated_kind = js_regex_generated_property_lookup_kind(name, name_len);
    if (generated_kind) return js_regex_generated_property_canonicalize_kind(generated_kind);

    if (js_regex_match_property_name(name, name_len, "Regional_Indicator") ||
        js_regex_match_property_name(name, name_len, "RI")) return JS_REGEX_PROP_REGIONAL_INDICATOR;
    if (js_regex_match_property_name(name, name_len, "Emoji_Modifier") ||
        js_regex_match_property_name(name, name_len, "EMod")) return JS_REGEX_PROP_EMOJI_MODIFIER;
    if (js_regex_match_property_name(name, name_len, "Join_Control") ||
        js_regex_match_property_name(name, name_len, "Join_C")) return JS_REGEX_PROP_JOIN_CONTROL;
    if (js_regex_match_property_name(name, name_len, "IDS_Trinary_Operator") ||
        js_regex_match_property_name(name, name_len, "IDST")) return JS_REGEX_PROP_IDS_TRINARY_OPERATOR;
    if (js_regex_match_property_name(name, name_len, "IDS_Binary_Operator") ||
        js_regex_match_property_name(name, name_len, "IDSB")) return JS_REGEX_PROP_IDS_BINARY_OPERATOR;
    if (js_regex_match_property_name(name, name_len, "Radical")) return JS_REGEX_PROP_RADICAL;
    if (js_regex_match_property_name(name, name_len, "Bidi_Control") ||
        js_regex_match_property_name(name, name_len, "Bidi_C")) return JS_REGEX_PROP_BIDI_CONTROL;
    if (js_regex_match_property_name(name, name_len, "Variation_Selector") ||
        js_regex_match_property_name(name, name_len, "VS")) return JS_REGEX_PROP_VARIATION_SELECTOR;
    if (js_regex_match_property_name(name, name_len, "Logical_Order_Exception") ||
        js_regex_match_property_name(name, name_len, "LOE")) return JS_REGEX_PROP_LOGICAL_ORDER_EXCEPTION;
    if (js_regex_match_property_name(name, name_len, "Deprecated") ||
        js_regex_match_property_name(name, name_len, "Dep")) return JS_REGEX_PROP_DEPRECATED;
    if (js_regex_match_property_name(name, name_len, "Bidi_Mirrored") ||
        js_regex_match_property_name(name, name_len, "Bidi_M")) return JS_REGEX_PROP_BIDI_MIRRORED;
    if (js_regex_match_property_name(name, name_len, "Default_Ignorable_Code_Point") ||
        js_regex_match_property_name(name, name_len, "DI")) return JS_REGEX_PROP_DEFAULT_IGNORABLE_CODE_POINT;
    if (js_regex_match_property_name(name, name_len, "Noncharacter_Code_Point") ||
        js_regex_match_property_name(name, name_len, "NChar")) return JS_REGEX_PROP_NONCHARACTER_CODE_POINT;
    if (js_regex_match_gc_alias(name, name_len, "Other", "C", NULL)) return JS_REGEX_PROP_OTHER;
    if (js_regex_match_gc_alias(name, name_len, "Unassigned", "Cn", NULL)) return JS_REGEX_PROP_UNASSIGNED;
    if (js_regex_match_gc_alias(name, name_len, "Letter", "L", NULL)) return JS_REGEX_PROP_LETTER;
    if (js_regex_match_gc_alias(name, name_len, "Cased_Letter", "LC", "L&")) return JS_REGEX_PROP_CASED_LETTER;
    if (js_regex_match_gc_alias(name, name_len, "Uppercase_Letter", "Lu", NULL)) return JS_REGEX_PROP_UPPERCASE_LETTER;
    if (js_regex_match_gc_alias(name, name_len, "Lowercase_Letter", "Ll", NULL)) return JS_REGEX_PROP_LOWERCASE_LETTER;
    if (js_regex_match_gc_alias(name, name_len, "Modifier_Letter", "Lm", NULL)) return JS_REGEX_PROP_MODIFIER_LETTER;
    if (js_regex_match_gc_alias(name, name_len, "Other_Letter", "Lo", NULL)) return JS_REGEX_PROP_OTHER_LETTER;
    if (js_regex_match_gc_alias(name, name_len, "Mark", "M", "Combining_Mark")) return JS_REGEX_PROP_MARK;
    if (js_regex_match_gc_alias(name, name_len, "Nonspacing_Mark", "Mn", NULL)) return JS_REGEX_PROP_NONSPACING_MARK;
    if (js_regex_match_gc_alias(name, name_len, "Spacing_Mark", "Mc", NULL)) return JS_REGEX_PROP_SPACING_MARK;
    if (js_regex_match_gc_alias(name, name_len, "Decimal_Number", "Nd", "digit")) return JS_REGEX_PROP_DECIMAL_NUMBER;
    if (js_regex_match_gc_alias(name, name_len, "Number", "N", NULL)) return JS_REGEX_PROP_NUMBER;
    if (js_regex_match_gc_alias(name, name_len, "Other_Number", "No", NULL)) return JS_REGEX_PROP_OTHER_NUMBER;
    if (js_regex_match_gc_alias(name, name_len, "Punctuation", "P", "punct")) return JS_REGEX_PROP_PUNCTUATION;
    if (js_regex_match_gc_alias(name, name_len, "Connector_Punctuation", "Pc", NULL)) return JS_REGEX_PROP_CONNECTOR_PUNCTUATION;
    if (js_regex_match_gc_alias(name, name_len, "Dash_Punctuation", "Pd", NULL)) return JS_REGEX_PROP_DASH_PUNCTUATION;
    if (js_regex_match_gc_alias(name, name_len, "Open_Punctuation", "Ps", NULL)) return JS_REGEX_PROP_OPEN_PUNCTUATION;
    if (js_regex_match_gc_alias(name, name_len, "Close_Punctuation", "Pe", NULL)) return JS_REGEX_PROP_CLOSE_PUNCTUATION;
    if (js_regex_match_gc_alias(name, name_len, "Initial_Punctuation", "Pi", NULL)) return JS_REGEX_PROP_INITIAL_PUNCTUATION;
    if (js_regex_match_gc_alias(name, name_len, "Line_Separator", "Zl", NULL)) return JS_REGEX_PROP_LINE_SEPARATOR;
    if (js_regex_match_gc_alias(name, name_len, "Control", "Cc", "cntrl")) return JS_REGEX_PROP_CONTROL;
    if (js_regex_match_gc_alias(name, name_len, "Modifier_Symbol", "Sk", NULL)) return JS_REGEX_PROP_MODIFIER_SYMBOL;
    if (js_regex_match_gc_alias(name, name_len, "Letter_Number", "Nl", NULL)) return JS_REGEX_PROP_LETTER_NUMBER;
    if (js_regex_match_gc_alias(name, name_len, "Space_Separator", "Zs", NULL)) return JS_REGEX_PROP_SPACE_SEPARATOR;
    if (js_regex_match_gc_alias(name, name_len, "Separator", "Z", NULL)) return JS_REGEX_PROP_SEPARATOR;
    if (js_regex_match_gc_alias(name, name_len, "Final_Punctuation", "Pf", NULL)) return JS_REGEX_PROP_FINAL_PUNCTUATION;
    if (js_regex_match_gc_alias(name, name_len, "Enclosing_Mark", "Me", NULL)) return JS_REGEX_PROP_ENCLOSING_MARK;
    if (js_regex_match_gc_alias(name, name_len, "Paragraph_Separator", "Zp", NULL)) return JS_REGEX_PROP_PARAGRAPH_SEPARATOR;
    if (js_regex_match_gc_alias(name, name_len, "Titlecase_Letter", "Lt", NULL)) return JS_REGEX_PROP_TITLECASE_LETTER;
    if (js_regex_match_gc_alias(name, name_len, "Other_Punctuation", "Po", NULL)) return JS_REGEX_PROP_OTHER_PUNCTUATION;
    if (js_regex_match_gc_alias(name, name_len, "Symbol", "S", NULL)) return JS_REGEX_PROP_SYMBOL;
    if (js_regex_match_gc_alias(name, name_len, "Math_Symbol", "Sm", NULL)) return JS_REGEX_PROP_MATH_SYMBOL;
    if (js_regex_match_gc_alias(name, name_len, "Currency_Symbol", "Sc", NULL)) return JS_REGEX_PROP_CURRENCY_SYMBOL;
    if (js_regex_match_gc_alias(name, name_len, "Other_Symbol", "So", NULL)) return JS_REGEX_PROP_OTHER_SYMBOL;
    if (js_regex_match_gc_alias(name, name_len, "Format", "Cf", NULL)) return JS_REGEX_PROP_FORMAT;
    if (js_regex_match_gc_alias(name, name_len, "Surrogate", "Cs", NULL)) return JS_REGEX_PROP_SURROGATE;
    if (js_regex_match_gc_alias(name, name_len, "Private_Use", "Co", NULL)) return JS_REGEX_PROP_PRIVATE_USE;

    if (js_regex_match_script_alias(name, name_len, "Unknown", "Zzzz")) return JS_REGEX_PROP_UNKNOWN_SCRIPT;
    if (js_regex_match_script_extension_alias(name, name_len, "Greek", "Grek")) {
        return JS_REGEX_PROP_SCRIPT_BASE + 22;
    }
    static const struct { const char* canonical; const char* alias; int id; } scripts[] = {
        {"Bengali", "Beng", 1}, {"Bopomofo", "Bopo", 2}, {"Cham", NULL, 3},
        {"Devanagari", "Deva", 4}, {"Ethiopic", "Ethi", 5}, {"Georgian", "Geor", 6},
        {"Greek", "Grek", 7}, {"Gujarati", "Gujr", 8}, {"Gurmukhi", "Guru", 9},
        {"Han", "Hani", 10}, {"Hiragana", "Hira", 11}, {"Inherited", "Zinh", 12},
        {"Kannada", "Knda", 13}, {"Khmer", "Khmr", 14}, {"Sinhala", "Sinh", 15},
        {"Tamil", "Taml", 16}, {"Telugu", "Telu", 17}, {"Thai", NULL, 18},
        {"Tibetan", "Tibt", 19}, {"Toto", NULL, 20}, {"Ahom", NULL, 21},
        {"Mongolian", "Mong", 23}, {"Malayalam", "Mlym", 24}, {"Lisu", NULL, 25},
        {"Lao", "Laoo", 26}, {"Katakana", "Kana", 27}, {"Newa", NULL, 28},
        {"Oriya", "Orya", 29}, {"Modi", NULL, 30},
    };
    for (int i = 0; i < (int)(sizeof(scripts) / sizeof(scripts[0])); i++) {
        if (js_regex_match_script_alias(name, name_len, scripts[i].canonical, scripts[i].alias)) {
            return JS_REGEX_PROP_SCRIPT_BASE + scripts[i].id;
        }
    }
    return 0;
}

static bool js_regex_range_contains(const JsRegexRange* ranges, int count, int cp) {
    if (cp < 0) return false;
    for (int i = 0; i < count; i++) {
        if (codepoint_interval_contains(&ranges[i], (uint32_t)cp)) return true;
    }
    return false;
}

static int js_regex_detect_simple_property_repeat(const char* pattern, int pattern_len) {
    if (pattern && pattern_len == 5 && pattern[0] == '^' && pattern[1] == '\\' &&
        pattern[3] == '+' && pattern[4] == '$') {
        switch (pattern[2]) {
        case 'd': return JS_REGEX_PROP_ASCII_DIGIT;
        case 'D': return -JS_REGEX_PROP_ASCII_DIGIT;
        case 'w': return JS_REGEX_PROP_ASCII_WORD;
        case 'W': return -JS_REGEX_PROP_ASCII_WORD;
        case 's': return JS_REGEX_PROP_JS_WHITESPACE;
        case 'S': return -JS_REGEX_PROP_JS_WHITESPACE;
        default: break;
        }
    }
    if (!pattern || pattern_len < 8) return 0;
    if (pattern[0] != '^' || pattern[1] != '\\') return 0;
    char p = pattern[2];
    if (p != 'p' && p != 'P') return 0;
    if (pattern[3] != '{' || pattern[pattern_len - 3] != '}' ||
        pattern[pattern_len - 2] != '+' || pattern[pattern_len - 1] != '$') {
        return 0;
    }
    const char* name = pattern + 4;
    int name_len = pattern_len - 7;
    int kind = js_regex_property_kind_from_name(name, name_len);
    if (!kind) return 0;
    return p == 'P' ? -kind : kind;
}

static int js_regex_detect_simple_property_search(const char* pattern, int pattern_len) {
    if (!pattern || pattern_len != 2 || pattern[0] != '\\') return 0;
    int mode = 0;
    switch (pattern[1]) {
    case 'd': mode = JS_REGEX_PROP_ASCII_DIGIT; break;
    case 'D': mode = -JS_REGEX_PROP_ASCII_DIGIT; break;
    case 'w': mode = JS_REGEX_PROP_ASCII_WORD; break;
    case 'W': mode = -JS_REGEX_PROP_ASCII_WORD; break;
    case 's': mode = JS_REGEX_PROP_JS_WHITESPACE; break;
    case 'S': mode = -JS_REGEX_PROP_JS_WHITESPACE; break;
    default: return 0;
    }
    return mode < 0 ? mode - JS_REGEX_PROP_SEARCH_MODE : mode + JS_REGEX_PROP_SEARCH_MODE;
}

static bool js_regex_contains_text(const char* text, int text_len, const char* needle) {
    int needle_len = (int)strlen(needle);
    if (!text || text_len < needle_len) return false;
    for (int i = 0; i <= text_len - needle_len; i++) {
        if (memcmp(text + i, needle, needle_len) == 0) return true;
    }
    return false;
}

static int js_regex_detect_property_repeat_loose(const char* pattern, int pattern_len) {
    if (!pattern || pattern_len <= 0) return 0;
    bool negate = js_regex_contains_text(pattern, pattern_len, "\\P{");
    if (js_regex_contains_text(pattern, pattern_len, "General_Category=Other") ||
        js_regex_contains_text(pattern, pattern_len, "gc=Other") ||
        js_regex_contains_text(pattern, pattern_len, "{Other}") ||
        js_regex_contains_text(pattern, pattern_len, "General_Category=C") ||
        js_regex_contains_text(pattern, pattern_len, "gc=C") ||
        js_regex_contains_text(pattern, pattern_len, "{C}")) {
        return negate ? -1 : 1;
    }
    if (js_regex_contains_text(pattern, pattern_len, "General_Category=Unassigned") ||
        js_regex_contains_text(pattern, pattern_len, "gc=Unassigned") ||
        js_regex_contains_text(pattern, pattern_len, "{Unassigned}") ||
        js_regex_contains_text(pattern, pattern_len, "General_Category=Cn") ||
        js_regex_contains_text(pattern, pattern_len, "gc=Cn") ||
        js_regex_contains_text(pattern, pattern_len, "{Cn}")) {
        return negate ? -2 : 2;
    }
    if (js_regex_contains_text(pattern, pattern_len, "General_Category=Decimal_Number") ||
        js_regex_contains_text(pattern, pattern_len, "gc=Decimal_Number") ||
        js_regex_contains_text(pattern, pattern_len, "{Decimal_Number}") ||
        js_regex_contains_text(pattern, pattern_len, "General_Category=digit") ||
        js_regex_contains_text(pattern, pattern_len, "gc=digit") ||
        js_regex_contains_text(pattern, pattern_len, "{digit}") ||
        js_regex_contains_text(pattern, pattern_len, "General_Category=Nd") ||
        js_regex_contains_text(pattern, pattern_len, "gc=Nd") ||
        js_regex_contains_text(pattern, pattern_len, "{Nd}")) {
        return negate ? -4 : 4;
    }
    if (js_regex_contains_text(pattern, pattern_len, "Script=Unknown") ||
        js_regex_contains_text(pattern, pattern_len, "Script_Extensions=Unknown") ||
        js_regex_contains_text(pattern, pattern_len, "sc=Unknown") ||
        js_regex_contains_text(pattern, pattern_len, "scx=Unknown") ||
        js_regex_contains_text(pattern, pattern_len, "{Unknown}") ||
        js_regex_contains_text(pattern, pattern_len, "Script=Zzzz") ||
        js_regex_contains_text(pattern, pattern_len, "Script_Extensions=Zzzz") ||
        js_regex_contains_text(pattern, pattern_len, "sc=Zzzz") ||
        js_regex_contains_text(pattern, pattern_len, "scx=Zzzz") ||
        js_regex_contains_text(pattern, pattern_len, "{Zzzz}")) {
        return negate ? -3 : 3;
    }
    return 0;
}

static int js_regex_detect_regexpu_identifier_class(const char* pattern, int pattern_len) {
    if (!pattern || pattern_len < 1024) return 0;
    if (!js_regex_contains_text(pattern, pattern_len, "\\uD800")) return 0;
    if (pattern_len >= 10 && strncmp(pattern, "(?:[A-Za-z", 10) == 0) {
        return JS_REGEX_PROP_IDENTIFIER_START;
    }
    // The ASCII prefix is 14 bytes (`(?:[` + `0-9A-Z_a-z`); the previous
    // 15-byte probe missed UnicodeIDContinue and routed every identifier
    // validation through the full RE2 matcher.
    if (pattern_len >= 14 && strncmp(pattern, "(?:[0-9A-Z_a-z", 14) == 0) {
        return JS_REGEX_PROP_IDENTIFIER_CONTINUE;
    }
    return 0;
}

static int js_regex_decode_utf8_permissive(const char* input, int input_len, int* offset) {
    unsigned char c0 = (unsigned char)input[*offset];
    if (c0 < 0x80) {
        (*offset)++;
        return c0;
    }
    int need = 0;
    int cp = 0;
    if ((c0 & 0xE0) == 0xC0) {
        need = 1;
        cp = c0 & 0x1F;
    } else if ((c0 & 0xF0) == 0xE0) {
        need = 2;
        cp = c0 & 0x0F;
    } else if ((c0 & 0xF8) == 0xF0) {
        need = 3;
        cp = c0 & 0x07;
    } else {
        (*offset)++;
        return c0;
    }
    if (*offset + need >= input_len) {
        (*offset)++;
        return c0;
    }
    for (int i = 1; i <= need; i++) {
        unsigned char cx = (unsigned char)input[*offset + i];
        if ((cx & 0xC0) != 0x80) {
            (*offset)++;
            return c0;
        }
        cp = (cp << 6) | (cx & 0x3F);
    }
    *offset += need + 1;
    return cp;
}

// Restrict this lane to one built-in character class with optional anchors and
// `+`. It preserves the ordinary matcher for groups, alternation, case-folded
// word classes, and multiline anchors while avoiding an RE2 scan of generated
// all-codepoint inputs.
bool js_regex_detect_simple_class(const char* pattern, int pattern_len,
        const JsRegExpCompileInfo* info, JsRegexSimpleClass* rd) {
    if (!pattern || pattern_len < 2 || !info || !rd) return false;
    int pos = 0;
    bool anchor_start = false;
    bool anchor_end = false;
    bool one_or_more = false;
    if (pattern[pos] == '^') {
        anchor_start = true;
        pos++;
    }
    if (pos + 1 >= pattern_len || pattern[pos] != '\\') return false;
    JsRegexSimpleClassKind kind = JS_REGEX_SIMPLE_CLASS_NONE;
    bool negated = false;
    switch (pattern[pos + 1]) {
    case 'd': kind = JS_REGEX_SIMPLE_CLASS_DIGIT; break;
    case 'D': kind = JS_REGEX_SIMPLE_CLASS_DIGIT; negated = true; break;
    case 'w': kind = JS_REGEX_SIMPLE_CLASS_WORD; break;
    case 'W': kind = JS_REGEX_SIMPLE_CLASS_WORD; negated = true; break;
    case 's': kind = JS_REGEX_SIMPLE_CLASS_WHITESPACE; break;
    case 'S': kind = JS_REGEX_SIMPLE_CLASS_WHITESPACE; negated = true; break;
    default: return false;
    }
    pos += 2;
    if (pos < pattern_len && pattern[pos] == '+') {
        one_or_more = true;
        pos++;
    }
    if (pos < pattern_len && pattern[pos] == '$') {
        anchor_end = true;
        pos++;
    }
    if (pos != pattern_len || (info->multiline && (anchor_start || anchor_end)) ||
            (info->ignore_case && kind == JS_REGEX_SIMPLE_CLASS_WORD)) {
        return false;
    }
    rd->kind = kind;
    rd->negated = negated;
    rd->one_or_more = one_or_more;
    rd->anchor_start = anchor_start;
    rd->anchor_end = anchor_end;
    return true;
}

static bool js_regex_simple_class_contains(JsRegexSimpleClassKind kind, int cp) {
    switch (kind) {
    case JS_REGEX_SIMPLE_CLASS_DIGIT:
        return cp >= '0' && cp <= '9';
    case JS_REGEX_SIMPLE_CLASS_WORD:
        return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') ||
            (cp >= 'a' && cp <= 'z') || cp == '_';
    case JS_REGEX_SIMPLE_CLASS_WHITESPACE:
        return js_is_whitespace_cp((uint32_t)cp);
    default:
        return false;
    }
}

static bool js_regex_simple_class_matches(const JsRegexSimpleClass* rd, int cp) {
    bool contains = js_regex_simple_class_contains(rd->kind, cp);
    return rd->negated ? !contains : contains;
}

bool js_regex_match_simple_class(const JsRegexSimpleClass* rd, const char* input,
        int input_len, int start_pos, bool sticky, int* match_start, int* match_end) {
    if (!rd || !input || start_pos < 0 || start_pos > input_len) return false;
    // `^` anchors to the subject start, not a sticky/global lastIndex.
    if (rd->anchor_start && start_pos != 0) return false;
    bool must_start = rd->anchor_start ||
        sticky;
    int candidate = start_pos;
    while (candidate < input_len) {
        int next = candidate;
        int cp = js_regex_decode_utf8_permissive(input, input_len, &next);
        if (!js_regex_simple_class_matches(rd, cp)) {
            if (must_start) return false;
            candidate = next;
            continue;
        }
        int end = next;
        if (rd->one_or_more) {
            while (end < input_len) {
                int following = end;
                int following_cp = js_regex_decode_utf8_permissive(input,
                    input_len, &following);
                if (!js_regex_simple_class_matches(rd, following_cp)) break;
                end = following;
            }
        }
        if (rd->anchor_end && end != input_len) {
            if (must_start) return false;
            candidate = next;
            continue;
        }
        *match_start = candidate;
        *match_end = end;
        return true;
    }
    return false;
}
JS_FORWARD_STATIC_EXPRESSION(bool, js_regex_is_noncharacter_cp, (int cp), ((cp >= 0xFDD0 && cp <= 0xFDEF) || (cp >= 0 && cp <= 0x10FFFF && (cp & 0xFFFE) == 0xFFFE)))

static bool js_regex_append_hex_property_class(std::string& out, int kind, bool negate) {
    const char* inner = NULL;
    const char* complement = NULL;
    if (kind == JS_REGEX_PROP_ASCII_HEX_DIGIT) {
        inner = "\\x{30}-\\x{39}\\x{41}-\\x{46}\\x{61}-\\x{66}";
        complement = "\\x{00}-\\x{2F}\\x{3A}-\\x{40}\\x{47}-\\x{60}\\x{67}-\\x{10FFFF}";
    } else if (kind == JS_REGEX_PROP_HEX_DIGIT) {
        inner = "\\x{30}-\\x{39}\\x{41}-\\x{46}\\x{61}-\\x{66}"
                "\\x{FF10}-\\x{FF19}\\x{FF21}-\\x{FF26}\\x{FF41}-\\x{FF46}";
        complement = "\\x{00}-\\x{2F}\\x{3A}-\\x{40}\\x{47}-\\x{60}\\x{67}-\\x{FF0F}"
                     "\\x{FF1A}-\\x{FF20}\\x{FF27}-\\x{FF40}\\x{FF47}-\\x{10FFFF}";
    } else {
        return false;
    }
    out += negate ? complement : inner;
    return true;
}

static bool js_regex_append_property_class_escape(std::string& out, const char* name,
                                                  int name_len, bool negate,
                                                  bool in_class) {
    int kind = js_regex_property_kind_from_name(name, name_len);
    if (!kind) return false;
    if (in_class) return js_regex_append_hex_property_class(out, kind, negate);
    std::string inner;
    if (!js_regex_append_hex_property_class(inner, kind, false)) return false;
    out += negate ? "[^" : "[";
    out += inner;
    out += "]";
    return true;
}

static bool js_regex_special_property_contains(int kind, int cp) {
    if (kind == JS_REGEX_PROP_ASCII) return cp >= 0 && cp <= 0x7F;
    if (kind == JS_REGEX_PROP_ANY) return cp >= 0 && cp <= 0x10FFFF;
    if (kind >= JS_REGEX_PROP_GENERATED_BASE) return js_regex_generated_property_kind_contains(kind, cp);
    if (kind == JS_REGEX_PROP_ASCII_DIGIT) return cp >= '0' && cp <= '9';
    if (kind == JS_REGEX_PROP_ASCII_HEX_DIGIT) {
        return (cp >= '0' && cp <= '9') ||
               (cp >= 'A' && cp <= 'F') ||
               (cp >= 'a' && cp <= 'f');
    }
    if (kind == JS_REGEX_PROP_HEX_DIGIT) {
        static const JsRegexRange ranges[] = {
            {0x000030,0x000039},{0x000041,0x000046},{0x000061,0x000066},
            {0x00FF10,0x00FF19},{0x00FF21,0x00FF26},{0x00FF41,0x00FF46}
        };
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_WHITE_SPACE) {
        static const JsRegexRange ranges[] = {
            {0x000020,0x000020},{0x000085,0x000085},{0x0000A0,0x0000A0},
            {0x001680,0x001680},{0x00202F,0x00202F},{0x00205F,0x00205F},
            {0x003000,0x003000},{0x000009,0x00000D},{0x002000,0x00200A},
            {0x002028,0x002029}
        };
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_PATTERN_WHITE_SPACE) {
        static const JsRegexRange ranges[] = {
            {0x000020,0x000020},{0x000085,0x000085},{0x000009,0x00000D},
            {0x00200E,0x00200F},{0x002028,0x002029}
        };
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_REGIONAL_INDICATOR) return cp >= 0x01F1E6 && cp <= 0x01F1FF;
    if (kind == JS_REGEX_PROP_EMOJI_MODIFIER) return cp >= 0x01F3FB && cp <= 0x01F3FF;
    if (kind == JS_REGEX_PROP_JOIN_CONTROL) return cp == 0x00200C || cp == 0x00200D;
    if (kind == JS_REGEX_PROP_IDS_TRINARY_OPERATOR) return cp >= 0x002FF2 && cp <= 0x002FF3;
    if (kind == JS_REGEX_PROP_IDS_BINARY_OPERATOR) {
        static const JsRegexRange ranges[] = {{0x0031EF,0x0031EF},{0x002FF0,0x002FF1},{0x002FF4,0x002FFD}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_RADICAL) {
        static const JsRegexRange ranges[] = {{0x002E80,0x002E99},{0x002E9B,0x002EF3},{0x002F00,0x002FD5}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_BIDI_CONTROL) {
        static const JsRegexRange ranges[] = {{0x00061C,0x00061C},{0x00200E,0x00200F},{0x00202A,0x00202E},{0x002066,0x002069}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_VARIATION_SELECTOR) {
        static const JsRegexRange ranges[] = {{0x00180F,0x00180F},{0x00180B,0x00180D},{0x00FE00,0x00FE0F},{0x0E0100,0x0E01EF}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_LOGICAL_ORDER_EXCEPTION) {
        static const JsRegexRange ranges[] = {
            {0x0019BA,0x0019BA},{0x00AAB9,0x00AAB9},{0x000E40,0x000E44},
            {0x000EC0,0x000EC4},{0x0019B5,0x0019B7},{0x00AAB5,0x00AAB6},
            {0x00AABB,0x00AABC}
        };
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_DEPRECATED) {
        static const JsRegexRange ranges[] = {
            {0x000149,0x000149},{0x000673,0x000673},{0x000F77,0x000F77},
            {0x000F79,0x000F79},{0x0E0001,0x0E0001},{0x0017A3,0x0017A4},
            {0x00206A,0x00206F},{0x002329,0x00232A}
        };
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_DEFAULT_IGNORABLE_CODE_POINT) {
        static const JsRegexRange ranges[] = {
            {0x0000AD,0x0000AD},{0x00034F,0x00034F},{0x00061C,0x00061C},
            {0x00115F,0x001160},{0x0017B4,0x0017B5},{0x00180B,0x00180F},
            {0x00200B,0x00200F},{0x00202A,0x00202E},{0x002060,0x00206F},
            {0x003164,0x003164},{0x00FE00,0x00FE0F},{0x00FEFF,0x00FEFF},
            {0x00FFA0,0x00FFA0},{0x00FFF0,0x00FFF8},{0x01BCA0,0x01BCA3},
            {0x01D173,0x01D17A},{0x0E0000,0x0E0000},{0x0E0002,0x0E001F},
            {0x0E0080,0x0E00FF},{0x0E0100,0x0E0FFF}
        };
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_NONCHARACTER_CODE_POINT) return js_regex_is_noncharacter_cp(cp);
    if (kind == JS_REGEX_PROP_ASCII_WORD) {
        return (cp >= '0' && cp <= '9') ||
               (cp >= 'A' && cp <= 'Z') ||
               (cp >= 'a' && cp <= 'z') ||
               cp == '_';
    }
    if (kind == JS_REGEX_PROP_JS_WHITESPACE) return js_is_whitespace_cp((uint32_t)cp);
    if (kind == JS_REGEX_PROP_OPEN_PUNCTUATION) {
        static const JsRegexRange ranges[] = {{0x28,0x28},{0x5B,0x5B},{0x7B,0x7B},{0xF3A,0xF3A},{0xF3C,0xF3C},{0x169B,0x169B},{0x201A,0x201A},{0x201E,0x201E},{0x2045,0x2045},{0x207D,0x207D},{0x208D,0x208D},{0x2308,0x2308},{0x230A,0x230A},{0x2329,0x2329},{0x2768,0x2768},{0x276A,0x276A},{0x276C,0x276C},{0x276E,0x276E},{0x2770,0x2770},{0x2772,0x2772},{0x2774,0x2774},{0x27C5,0x27C5},{0x27E6,0x27E6},{0x27E8,0x27E8},{0x27EA,0x27EA},{0x27EC,0x27EC},{0x27EE,0x27EE},{0x2983,0x2983},{0x2985,0x2985},{0x2987,0x2987},{0x2989,0x2989},{0x298B,0x298B},{0x298D,0x298D},{0x298F,0x298F},{0x2991,0x2991},{0x2993,0x2993},{0x2995,0x2995},{0x2997,0x2997},{0x29D8,0x29D8},{0x29DA,0x29DA},{0x29FC,0x29FC},{0x2E22,0x2E22},{0x2E24,0x2E24},{0x2E26,0x2E26},{0x2E28,0x2E28},{0x2E42,0x2E42},{0x2E55,0x2E55},{0x2E57,0x2E57},{0x2E59,0x2E59},{0x2E5B,0x2E5B},{0x3008,0x3008},{0x300A,0x300A},{0x300C,0x300C},{0x300E,0x300E},{0x3010,0x3010},{0x3014,0x3014},{0x3016,0x3016},{0x3018,0x3018},{0x301A,0x301A},{0x301D,0x301D},{0xFD3F,0xFD3F},{0xFE17,0xFE17},{0xFE35,0xFE35},{0xFE37,0xFE37},{0xFE39,0xFE39},{0xFE3B,0xFE3B},{0xFE3D,0xFE3D},{0xFE3F,0xFE3F},{0xFE41,0xFE41},{0xFE43,0xFE43},{0xFE47,0xFE47},{0xFE59,0xFE59},{0xFE5B,0xFE5B},{0xFE5D,0xFE5D},{0xFF08,0xFF08},{0xFF3B,0xFF3B},{0xFF5B,0xFF5B},{0xFF5F,0xFF5F},{0xFF62,0xFF62}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_LINE_SEPARATOR) return cp == 0x2028;
    if (kind == JS_REGEX_PROP_MODIFIER_SYMBOL) {
        static const JsRegexRange ranges[] = {{0x5E,0x5E},{0x60,0x60},{0xA8,0xA8},{0xAF,0xAF},{0xB4,0xB4},{0xB8,0xB8},{0x2ED,0x2ED},{0x375,0x375},{0x888,0x888},{0x1FBD,0x1FBD},{0xAB5B,0xAB5B},{0xFF3E,0xFF3E},{0xFF40,0xFF40},{0xFFE3,0xFFE3},{0x2C2,0x2C5},{0x2D2,0x2DF},{0x2E5,0x2EB},{0x2EF,0x2FF},{0x384,0x385},{0x1FBF,0x1FC1},{0x1FCD,0x1FCF},{0x1FDD,0x1FDF},{0x1FED,0x1FEF},{0x1FFD,0x1FFE},{0x309B,0x309C},{0xA700,0xA716},{0xA720,0xA721},{0xA789,0xA78A},{0xAB6A,0xAB6B},{0xFBB2,0xFBC2},{0x1F3FB,0x1F3FF}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_LETTER_NUMBER) {
        static const JsRegexRange ranges[] = {{0x3007,0x3007},{0x10341,0x10341},{0x1034A,0x1034A},{0x16EE,0x16F0},{0x2160,0x2182},{0x2185,0x2188},{0x3021,0x3029},{0x3038,0x303A},{0xA6E6,0xA6EF},{0x10140,0x10174},{0x103D1,0x103D5},{0x12400,0x1246E}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_SPACE_SEPARATOR) {
        static const JsRegexRange ranges[] = {{0x20,0x20},{0xA0,0xA0},{0x1680,0x1680},{0x202F,0x202F},{0x205F,0x205F},{0x3000,0x3000},{0x2000,0x200A}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_SEPARATOR) {
        static const JsRegexRange ranges[] = {{0x20,0x20},{0xA0,0xA0},{0x1680,0x1680},{0x202F,0x202F},{0x205F,0x205F},{0x3000,0x3000},{0x2000,0x200A},{0x2028,0x2029}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_FINAL_PUNCTUATION) {
        static const JsRegexRange ranges[] = {{0xBB,0xBB},{0x2019,0x2019},{0x201D,0x201D},{0x203A,0x203A},{0x2E03,0x2E03},{0x2E05,0x2E05},{0x2E0A,0x2E0A},{0x2E0D,0x2E0D},{0x2E1D,0x2E1D},{0x2E21,0x2E21}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_ENCLOSING_MARK) {
        static const JsRegexRange ranges[] = {{0x1ABE,0x1ABE},{0x488,0x489},{0x20DD,0x20E0},{0x20E2,0x20E4},{0xA670,0xA672}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_PARAGRAPH_SEPARATOR) return cp == 0x2029;
    if (kind == JS_REGEX_PROP_TITLECASE_LETTER) {
        static const JsRegexRange ranges[] = {{0x1C5,0x1C5},{0x1C8,0x1C8},{0x1CB,0x1CB},{0x1F2,0x1F2},{0x1FBC,0x1FBC},{0x1FCC,0x1FCC},{0x1FFC,0x1FFC},{0x1F88,0x1F8F},{0x1F98,0x1F9F},{0x1FA8,0x1FAF}};
        return js_regex_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    if (kind == JS_REGEX_PROP_SPACING_MARK) {
        static const JsRegexRange ranges[] = {
            {0x0903,0x0903},{0x093b,0x093b},{0x093e,0x0940},{0x0949,0x094c},
            {0x094e,0x094f},{0x0982,0x0983},{0x09be,0x09c0},{0x09c7,0x09c8},
            {0x09cb,0x09cc},{0x09d7,0x09d7},{0x0a03,0x0a03},{0x0a3e,0x0a40},
            {0x0a83,0x0a83},{0x0abe,0x0ac0},{0x0ac9,0x0ac9},{0x0acb,0x0acc},
            {0x0b02,0x0b03},{0x0b3e,0x0b3e},{0x0b40,0x0b40},{0x0b47,0x0b48},
            {0x0b4b,0x0b4c},{0x0b57,0x0b57},{0x0bbe,0x0bbf},{0x0bc1,0x0bc2},
            {0x0bc6,0x0bc8},{0x0bca,0x0bcc},{0x0bd7,0x0bd7},{0x0c01,0x0c03},
            {0x0c41,0x0c44},{0x0c82,0x0c83},{0x0cbe,0x0cbe},{0x0cc0,0x0cc4},
            {0x0cc7,0x0cc8},{0x0cca,0x0ccb},{0x0cd5,0x0cd6},{0x0cf3,0x0cf3},
            {0x0d02,0x0d03},{0x0d3e,0x0d40},{0x0d46,0x0d48},{0x0d4a,0x0d4c},
            {0x0d57,0x0d57},{0x0d82,0x0d83},{0x0dcf,0x0dd1},{0x0dd8,0x0ddf},
            {0x0df2,0x0df3},{0x0f3e,0x0f3f},{0x0f7f,0x0f7f},{0x102b,0x102c},
            {0x1031,0x1031},{0x1038,0x1038},{0x103b,0x103c},{0x1056,0x1057},
            {0x1062,0x1064},{0x1067,0x106d},{0x1083,0x1084},{0x1087,0x108c},
            {0x108f,0x108f},{0x109a,0x109c},{0x1715,0x1715},{0x1734,0x1734},
            {0x17b6,0x17b6},{0x17be,0x17c5},{0x17c7,0x17c8},{0x1923,0x1926},
            {0x1929,0x192b},{0x1930,0x1931},{0x1933,0x1938},{0x1a19,0x1a1a},
            {0x1a55,0x1a55},{0x1a57,0x1a57},{0x1a61,0x1a61},{0x1a63,0x1a64},
            {0x1a6d,0x1a72},{0x1b04,0x1b04},{0x1b35,0x1b35},{0x1b3b,0x1b3b},
            {0x1b3d,0x1b41},{0x1b43,0x1b44},{0x1b82,0x1b82},{0x1ba1,0x1ba1},
            {0x1ba6,0x1ba7},{0x1baa,0x1baa},{0x1be7,0x1be7},{0x1bea,0x1bec},
            {0x1bee,0x1bee},{0x1bf2,0x1bf3},{0x1c24,0x1c2b},{0x1c34,0x1c35},
            {0x1ce1,0x1ce1},{0x1cf7,0x1cf7},{0x302e,0x302f},{0xa823,0xa824},
            {0xa827,0xa827},{0xa880,0xa881},{0xa8b4,0xa8c3},{0xa952,0xa953},
            {0xa983,0xa983},{0xa9b4,0xa9b5},{0xa9ba,0xa9bb},{0xa9be,0xa9c0},
            {0xaa2f,0xaa30},{0xaa33,0xaa34},{0xaa4d,0xaa4d},{0xaa7b,0xaa7b},
            {0xaa7d,0xaa7d},{0xaaeb,0xaaeb},{0xaaee,0xaaef},{0xaaf5,0xaaf5},
            {0xabe3,0xabe4},{0xabe6,0xabe7},{0xabe9,0xabea},{0xabec,0xabec},
            {0x11000,0x11000},{0x11002,0x11002},{0x11082,0x11082},{0x110b0,0x110b2},
            {0x110b7,0x110b8},{0x1112c,0x1112c},{0x11145,0x11146},{0x11182,0x11182},
            {0x111b3,0x111b5},{0x111bf,0x111c0},{0x111ce,0x111ce},{0x1122c,0x1122e},
            {0x11232,0x11233},{0x11235,0x11235},{0x112e0,0x112e2},{0x11302,0x11303},
            {0x1133e,0x1133f},{0x11341,0x11344},{0x11347,0x11348},{0x1134b,0x1134d},
            {0x11357,0x11357},{0x11362,0x11363},{0x113b8,0x113ba},{0x113c2,0x113c2},
            {0x113c5,0x113c5},{0x113c7,0x113ca},{0x113cc,0x113cd},{0x113cf,0x113cf},
            {0x11435,0x11437},{0x11440,0x11441},{0x11445,0x11445},{0x114b0,0x114b2},
            {0x114b9,0x114b9},{0x114bb,0x114be},{0x114c1,0x114c1},{0x115af,0x115b1},
            {0x115b8,0x115bb},{0x115be,0x115be},{0x11630,0x11632},{0x1163b,0x1163c},
            {0x1163e,0x1163e},{0x116ac,0x116ac},{0x116ae,0x116af},{0x116b6,0x116b6},
            {0x1171e,0x1171e},{0x11720,0x11721},{0x11726,0x11726},{0x1182c,0x1182e},
            {0x11838,0x11838},{0x11930,0x11935},{0x11937,0x11938},{0x1193d,0x1193d},
            {0x11940,0x11940},{0x11942,0x11942},{0x119d1,0x119d3},{0x119dc,0x119df},
            {0x119e4,0x119e4},{0x11a39,0x11a39},{0x11a57,0x11a58},{0x11a97,0x11a97},
            {0x11c2f,0x11c2f},{0x11c3e,0x11c3e},{0x11ca9,0x11ca9},{0x11cb1,0x11cb1},
            {0x11cb4,0x11cb4},{0x11d8a,0x11d8e},{0x11d93,0x11d94},{0x11d96,0x11d96},
            {0x11ef5,0x11ef6},{0x11f03,0x11f03},{0x11f34,0x11f35},{0x11f3e,0x11f3f},
            {0x11f41,0x11f41},{0x1612a,0x1612c},{0x16f51,0x16f87},{0x16ff0,0x16ff1},
            {0x1d165,0x1d166},{0x1d16d,0x1d172}
        };
        return js_regex_sorted_range_contains(ranges, sizeof(ranges) / sizeof(ranges[0]), cp);
    }
    const utf8proc_property_t* prop = utf8proc_get_property((utf8proc_int32_t)cp);
    utf8proc_category_t cat = utf8proc_category((utf8proc_int32_t)cp);
    if (kind == JS_REGEX_PROP_ASSIGNED) return cat != UTF8PROC_CATEGORY_CN;
    if (kind == JS_REGEX_PROP_IDENTIFIER_START) {
        if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z')) return true;
        return cat == UTF8PROC_CATEGORY_LU || cat == UTF8PROC_CATEGORY_LL ||
               cat == UTF8PROC_CATEGORY_LT || cat == UTF8PROC_CATEGORY_LM ||
               cat == UTF8PROC_CATEGORY_LO || cat == UTF8PROC_CATEGORY_NL;
    }
    if (kind == JS_REGEX_PROP_IDENTIFIER_CONTINUE) {
        if ((cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') ||
                cp == '_' || (cp >= 'a' && cp <= 'z')) return true;
        if (cp == 0x200C || cp == 0x200D) return true;
        return cat == UTF8PROC_CATEGORY_LU || cat == UTF8PROC_CATEGORY_LL ||
               cat == UTF8PROC_CATEGORY_LT || cat == UTF8PROC_CATEGORY_LM ||
               cat == UTF8PROC_CATEGORY_LO || cat == UTF8PROC_CATEGORY_NL ||
               cat == UTF8PROC_CATEGORY_MN || cat == UTF8PROC_CATEGORY_MC ||
               cat == UTF8PROC_CATEGORY_ND || cat == UTF8PROC_CATEGORY_PC;
    }
    if (kind == JS_REGEX_PROP_BIDI_MIRRORED) return prop && prop->bidi_mirrored;
    if (kind == JS_REGEX_PROP_CASED) {
        return utf8proc_islower((utf8proc_int32_t)cp) ||
               utf8proc_isupper((utf8proc_int32_t)cp) ||
               cat == UTF8PROC_CATEGORY_LT;
    }
    if (kind == JS_REGEX_PROP_CHANGES_WHEN_CASEFOLDED) {
        return prop && prop->casefold_seqindex != UINT16_MAX;
    }
    if (kind == JS_REGEX_PROP_CHANGES_WHEN_LOWERCASED) {
        return utf8proc_tolower((utf8proc_int32_t)cp) != cp;
    }
    if (kind == JS_REGEX_PROP_CHANGES_WHEN_TITLECASED) {
        return utf8proc_totitle((utf8proc_int32_t)cp) != cp;
    }
    if (kind == JS_REGEX_PROP_CHANGES_WHEN_UPPERCASED) {
        return utf8proc_toupper((utf8proc_int32_t)cp) != cp;
    }
    if (kind == JS_REGEX_PROP_CHANGES_WHEN_CASEMAPPED) {
        return utf8proc_tolower((utf8proc_int32_t)cp) != cp ||
               utf8proc_toupper((utf8proc_int32_t)cp) != cp ||
               utf8proc_totitle((utf8proc_int32_t)cp) != cp;
    }
    if (kind == JS_REGEX_PROP_DEFAULT_IGNORABLE_CODE_POINT) return prop && prop->ignorable;
    if (kind == JS_REGEX_PROP_LOWERCASE) return utf8proc_islower((utf8proc_int32_t)cp);
    if (kind == JS_REGEX_PROP_UPPERCASE) return utf8proc_isupper((utf8proc_int32_t)cp);
    if (kind == JS_REGEX_PROP_OTHER) return js_regex_unicode_is_other_category(cat);
    if (kind == JS_REGEX_PROP_UNASSIGNED) return cat == UTF8PROC_CATEGORY_CN;
    if (kind == JS_REGEX_PROP_UNKNOWN_SCRIPT) {
        return cat == UTF8PROC_CATEGORY_CN ||
               cat == UTF8PROC_CATEGORY_CS ||
               cat == UTF8PROC_CATEGORY_CO;
    }
    if (kind == JS_REGEX_PROP_LETTER) {
        return cat == UTF8PROC_CATEGORY_LU || cat == UTF8PROC_CATEGORY_LL ||
               cat == UTF8PROC_CATEGORY_LT || cat == UTF8PROC_CATEGORY_LM ||
               cat == UTF8PROC_CATEGORY_LO;
    }
    if (kind == JS_REGEX_PROP_CASED_LETTER) {
        return cat == UTF8PROC_CATEGORY_LU || cat == UTF8PROC_CATEGORY_LL ||
               cat == UTF8PROC_CATEGORY_LT;
    }
    if (kind == JS_REGEX_PROP_UPPERCASE_LETTER) return cat == UTF8PROC_CATEGORY_LU;
    if (kind == JS_REGEX_PROP_LOWERCASE_LETTER) return cat == UTF8PROC_CATEGORY_LL;
    if (kind == JS_REGEX_PROP_MODIFIER_LETTER) return cat == UTF8PROC_CATEGORY_LM;
    if (kind == JS_REGEX_PROP_OTHER_LETTER) return cat == UTF8PROC_CATEGORY_LO;
    if (kind == JS_REGEX_PROP_MARK) {
        return cat == UTF8PROC_CATEGORY_MN || cat == UTF8PROC_CATEGORY_MC ||
               cat == UTF8PROC_CATEGORY_ME;
    }
    if (kind == JS_REGEX_PROP_NONSPACING_MARK) return cat == UTF8PROC_CATEGORY_MN;
    if (kind == JS_REGEX_PROP_NUMBER) {
        return cat == UTF8PROC_CATEGORY_ND || cat == UTF8PROC_CATEGORY_NL ||
               cat == UTF8PROC_CATEGORY_NO;
    }
    if (kind == JS_REGEX_PROP_OTHER_NUMBER) return cat == UTF8PROC_CATEGORY_NO;
    if (kind == JS_REGEX_PROP_PUNCTUATION) {
        return cat == UTF8PROC_CATEGORY_PC || cat == UTF8PROC_CATEGORY_PD ||
               cat == UTF8PROC_CATEGORY_PS || cat == UTF8PROC_CATEGORY_PE ||
               cat == UTF8PROC_CATEGORY_PI || cat == UTF8PROC_CATEGORY_PF ||
               cat == UTF8PROC_CATEGORY_PO;
    }
    if (kind == JS_REGEX_PROP_CONNECTOR_PUNCTUATION) return cat == UTF8PROC_CATEGORY_PC;
    if (kind == JS_REGEX_PROP_DASH_PUNCTUATION) return cat == UTF8PROC_CATEGORY_PD;
    if (kind == JS_REGEX_PROP_CLOSE_PUNCTUATION) return cat == UTF8PROC_CATEGORY_PE;
    if (kind == JS_REGEX_PROP_INITIAL_PUNCTUATION) return cat == UTF8PROC_CATEGORY_PI;
    if (kind == JS_REGEX_PROP_OTHER_PUNCTUATION) return cat == UTF8PROC_CATEGORY_PO;
    if (kind == JS_REGEX_PROP_SYMBOL) {
        return cat == UTF8PROC_CATEGORY_SM || cat == UTF8PROC_CATEGORY_SC ||
               cat == UTF8PROC_CATEGORY_SK || cat == UTF8PROC_CATEGORY_SO;
    }
    if (kind == JS_REGEX_PROP_MATH_SYMBOL) return cat == UTF8PROC_CATEGORY_SM;
    if (kind == JS_REGEX_PROP_CURRENCY_SYMBOL) return cat == UTF8PROC_CATEGORY_SC;
    if (kind == JS_REGEX_PROP_OTHER_SYMBOL) return cat == UTF8PROC_CATEGORY_SO;
    if (kind == JS_REGEX_PROP_FORMAT) return cat == UTF8PROC_CATEGORY_CF;
    if (kind == JS_REGEX_PROP_CONTROL) return cat == UTF8PROC_CATEGORY_CC;
    if (kind == JS_REGEX_PROP_SURROGATE) return cat == UTF8PROC_CATEGORY_CS;
    if (kind == JS_REGEX_PROP_PRIVATE_USE) return cat == UTF8PROC_CATEGORY_CO;
    if (kind == JS_REGEX_PROP_DECIMAL_NUMBER) {
        static const struct { int first; int last; } nd_ranges[] = {
            {0x000030, 0x000039}, {0x000660, 0x000669}, {0x0006F0, 0x0006F9},
            {0x0007C0, 0x0007C9}, {0x000966, 0x00096F}, {0x0009E6, 0x0009EF},
            {0x000A66, 0x000A6F}, {0x000AE6, 0x000AEF}, {0x000B66, 0x000B6F},
            {0x000BE6, 0x000BEF}, {0x000C66, 0x000C6F}, {0x000CE6, 0x000CEF},
            {0x000D66, 0x000D6F}, {0x000DE6, 0x000DEF}, {0x000E50, 0x000E59},
            {0x000ED0, 0x000ED9}, {0x000F20, 0x000F29}, {0x001040, 0x001049},
            {0x001090, 0x001099}, {0x0017E0, 0x0017E9}, {0x001810, 0x001819},
            {0x001946, 0x00194F}, {0x0019D0, 0x0019D9}, {0x001A80, 0x001A89},
            {0x001A90, 0x001A99}, {0x001B50, 0x001B59}, {0x001BB0, 0x001BB9},
            {0x001C40, 0x001C49}, {0x001C50, 0x001C59}, {0x00A620, 0x00A629},
            {0x00A8D0, 0x00A8D9}, {0x00A900, 0x00A909}, {0x00A9D0, 0x00A9D9},
            {0x00A9F0, 0x00A9F9}, {0x00AA50, 0x00AA59}, {0x00ABF0, 0x00ABF9},
            {0x00FF10, 0x00FF19}, {0x0104A0, 0x0104A9}, {0x010D30, 0x010D39},
            {0x010D40, 0x010D49}, {0x011066, 0x01106F}, {0x0110F0, 0x0110F9},
            {0x011136, 0x01113F}, {0x0111D0, 0x0111D9}, {0x0112F0, 0x0112F9},
            {0x011450, 0x011459}, {0x0114D0, 0x0114D9}, {0x011650, 0x011659},
            {0x0116C0, 0x0116C9}, {0x0116D0, 0x0116E3}, {0x011730, 0x011739},
            {0x0118E0, 0x0118E9}, {0x011950, 0x011959}, {0x011BF0, 0x011BF9},
            {0x011C50, 0x011C59}, {0x011D50, 0x011D59}, {0x011DA0, 0x011DA9},
            {0x011F50, 0x011F59}, {0x016130, 0x016139},
            {0x016A60, 0x016A69}, {0x016AC0, 0x016AC9}, {0x016B50, 0x016B59},
            {0x016D70, 0x016D79}, {0x01CCF0, 0x01CCF9}, {0x01D7CE, 0x01D7FF},
            {0x01E140, 0x01E149}, {0x01E2F0, 0x01E2F9}, {0x01E4F0, 0x01E4F9},
            {0x01E5F1, 0x01E5FA}, {0x01E950, 0x01E959}, {0x01FBF0, 0x01FBF9},
        };
        for (int i = 0; i < (int)(sizeof(nd_ranges) / sizeof(nd_ranges[0])); i++) {
            if (cp >= nd_ranges[i].first && cp <= nd_ranges[i].last) return true;
        }
        return false;
    }
    if (kind >= JS_REGEX_PROP_SCRIPT_BASE) {
        static const JsRegexRange bengali[] = {{0x9B2,0x9B2},{0x9D7,0x9D7},{0x980,0x983},{0x985,0x98C},{0x98F,0x990},{0x993,0x9A8},{0x9AA,0x9B0},{0x9B6,0x9B9},{0x9BC,0x9C4},{0x9C7,0x9C8},{0x9CB,0x9CE},{0x9DC,0x9DD},{0x9DF,0x9E3},{0x9E6,0x9FE}};
        static const JsRegexRange bopomofo[] = {{0x2EA,0x2EB},{0x3105,0x312F},{0x31A0,0x31BF}};
        static const JsRegexRange cham[] = {{0xAA00,0xAA36},{0xAA40,0xAA4D},{0xAA50,0xAA59},{0xAA5C,0xAA5F}};
        static const JsRegexRange devanagari[] = {{0x900,0x950},{0x955,0x963},{0x966,0x97F},{0xA8E0,0xA8FF},{0x11B00,0x11B09}};
        static const JsRegexRange ethiopic[] = {{0x1258,0x1258},{0x12C0,0x12C0},{0x1200,0x1248},{0x124A,0x124D},{0x1250,0x1256},{0x125A,0x125D},{0x1260,0x1288},{0x128A,0x128D},{0x1290,0x12B0},{0x12B2,0x12B5},{0x12B8,0x12BE},{0x12C2,0x12C5},{0x12C8,0x12D6},{0x12D8,0x1310},{0x1312,0x1315},{0x1318,0x135A},{0x135D,0x137C},{0x1380,0x1399},{0x2D80,0x2D96},{0x2DA0,0x2DA6},{0x2DA8,0x2DAE},{0x2DB0,0x2DB6},{0x2DB8,0x2DBE},{0x2DC0,0x2DC6},{0x2DC8,0x2DCE},{0x2DD0,0x2DD6},{0x2DD8,0x2DDE},{0xAB01,0xAB06},{0xAB09,0xAB0E},{0xAB11,0xAB16},{0xAB20,0xAB26},{0xAB28,0xAB2E},{0x1E7E0,0x1E7E6},{0x1E7E8,0x1E7EB},{0x1E7ED,0x1E7EE},{0x1E7F0,0x1E7FE}};
        static const JsRegexRange georgian[] = {{0x10C7,0x10C7},{0x10CD,0x10CD},{0x2D27,0x2D27},{0x2D2D,0x2D2D},{0x10A0,0x10C5},{0x10D0,0x10FA},{0x10FC,0x10FF},{0x1C90,0x1CBA},{0x1CBD,0x1CBF},{0x2D00,0x2D25}};
        static const JsRegexRange greek[] = {{0x37F,0x37F},{0x384,0x384},{0x386,0x386},{0x38C,0x38C},{0x1DBF,0x1DBF},{0x1F59,0x1F59},{0x1F5B,0x1F5B},{0x1F5D,0x1F5D},{0x2126,0x2126},{0xAB65,0xAB65},{0x101A0,0x101A0},{0x370,0x373},{0x375,0x377},{0x37A,0x37D},{0x388,0x38A},{0x38E,0x3A1},{0x3A3,0x3E1},{0x3F0,0x3FF},{0x1D26,0x1D2A},{0x1D5D,0x1D61},{0x1D66,0x1D6A},{0x1F00,0x1F15},{0x1F18,0x1F1D},{0x1F20,0x1F45},{0x1F48,0x1F4D},{0x1F50,0x1F57},{0x1F5F,0x1F7D},{0x1F80,0x1FB4},{0x1FB6,0x1FC4},{0x1FC6,0x1FD3},{0x1FD6,0x1FDB},{0x1FDD,0x1FEF},{0x1FF2,0x1FF4},{0x1FF6,0x1FFE},{0x10140,0x1018E},{0x1D200,0x1D245}};
        static const JsRegexRange gujarati[] = {{0xAD0,0xAD0},{0xA81,0xA83},{0xA85,0xA8D},{0xA8F,0xA91},{0xA93,0xAA8},{0xAAA,0xAB0},{0xAB2,0xAB3},{0xAB5,0xAB9},{0xABC,0xAC5},{0xAC7,0xAC9},{0xACB,0xACD},{0xAE0,0xAE3},{0xAE6,0xAF1},{0xAF9,0xAFF}};
        static const JsRegexRange gurmukhi[] = {{0xA3C,0xA3C},{0xA51,0xA51},{0xA5E,0xA5E},{0xA01,0xA03},{0xA05,0xA0A},{0xA0F,0xA10},{0xA13,0xA28},{0xA2A,0xA30},{0xA32,0xA33},{0xA35,0xA36},{0xA38,0xA39},{0xA3E,0xA42},{0xA47,0xA48},{0xA4B,0xA4D},{0xA59,0xA5C},{0xA66,0xA76}};
        static const JsRegexRange hiragana[] = {{0x1B132,0x1B132},{0x1F200,0x1F200},{0x3041,0x3096},{0x309D,0x309F},{0x1B001,0x1B11F},{0x1B150,0x1B152}};
        static const JsRegexRange inherited[] = {{0x670,0x670},{0x1CED,0x1CED},{0x1CF4,0x1CF4},{0x101FD,0x101FD},{0x102E0,0x102E0},{0x1133B,0x1133B},{0x300,0x36F},{0x485,0x486},{0x64B,0x655},{0x951,0x954},{0x1AB0,0x1ACE},{0x1CD0,0x1CD2},{0x1CD4,0x1CE0},{0x1CE2,0x1CE8},{0x1CF8,0x1CF9},{0x1DC0,0x1DFF},{0x200C,0x200D},{0x20D0,0x20F0},{0x302A,0x302D},{0x3099,0x309A},{0xFE00,0xFE0F},{0xFE20,0xFE2D},{0x1CF00,0x1CF2D},{0x1CF30,0x1CF46},{0x1D167,0x1D169},{0x1D17B,0x1D182},{0x1D185,0x1D18B},{0x1D1AA,0x1D1AD},{0xE0100,0xE01EF}};
        static const JsRegexRange kannada[] = {{0xC80,0xC8C},{0xC8E,0xC90},{0xC92,0xCA8},{0xCAA,0xCB3},{0xCB5,0xCB9},{0xCBC,0xCC4},{0xCC6,0xCC8},{0xCCA,0xCCD},{0xCD5,0xCD6},{0xCDD,0xCDE},{0xCE0,0xCE3},{0xCE6,0xCEF},{0xCF1,0xCF3}};
        static const JsRegexRange khmer[] = {{0x1780,0x17DD},{0x17E0,0x17E9},{0x17F0,0x17F9},{0x19E0,0x19FF}};
        static const JsRegexRange sinhala[] = {{0xDBD,0xDBD},{0xDCA,0xDCA},{0xDD6,0xDD6},{0xD81,0xD83},{0xD85,0xD96},{0xD9A,0xDB1},{0xDB3,0xDBB},{0xDC0,0xDC6},{0xDCF,0xDD4},{0xDD8,0xDDF},{0xDE6,0xDEF},{0xDF2,0xDF4},{0x111E1,0x111F4}};
        static const JsRegexRange tamil[] = {{0xB9C,0xB9C},{0xBD0,0xBD0},{0xBD7,0xBD7},{0x11FFF,0x11FFF},{0xB82,0xB83},{0xB85,0xB8A},{0xB8E,0xB90},{0xB92,0xB95},{0xB99,0xB9A},{0xB9E,0xB9F},{0xBA3,0xBA4},{0xBA8,0xBAA},{0xBAE,0xBB9},{0xBBE,0xBC2},{0xBC6,0xBC8},{0xBCA,0xBCD},{0xBE6,0xBFA},{0x11FC0,0x11FF1}};
        static const JsRegexRange telugu[] = {{0xC5D,0xC5D},{0xC00,0xC0C},{0xC0E,0xC10},{0xC12,0xC28},{0xC2A,0xC39},{0xC3C,0xC44},{0xC46,0xC48},{0xC4A,0xC4D},{0xC55,0xC56},{0xC58,0xC5A},{0xC60,0xC63},{0xC66,0xC6F},{0xC77,0xC7F}};
        static const JsRegexRange thai[] = {{0xE01,0xE3A},{0xE40,0xE5B}};
        static const JsRegexRange tibetan[] = {{0xF00,0xF47},{0xF49,0xF6C},{0xF71,0xF97},{0xF99,0xFBC},{0xFBE,0xFCC},{0xFCE,0xFD4},{0xFD9,0xFDA}};
        static const JsRegexRange toto[] = {{0x1E290,0x1E2AE}};
        static const JsRegexRange ahom[] = {{0x11700,0x1171A},{0x1171D,0x1172B},{0x11730,0x11746}};
        static const JsRegexRange greek_ext[] = {{0xB7,0xB7},{0x300,0x301},{0x304,0x304},{0x306,0x306},{0x308,0x308},{0x313,0x313},{0x342,0x342},{0x345,0x345},{0x374,0x374},{0x37F,0x37F},{0x384,0x384},{0x386,0x386},{0x38C,0x38C},{0x1F59,0x1F59},{0x1F5B,0x1F5B},{0x1F5D,0x1F5D},{0x205D,0x205D},{0x2126,0x2126},{0xAB65,0xAB65},{0x101A0,0x101A0},{0x370,0x377},{0x37A,0x37D},{0x388,0x38A},{0x38E,0x3A1},{0x3A3,0x3E1},{0x3F0,0x3FF},{0x1D26,0x1D2A},{0x1D5D,0x1D61},{0x1D66,0x1D6A},{0x1DBF,0x1DC1},{0x1F00,0x1F15},{0x1F18,0x1F1D},{0x1F20,0x1F45},{0x1F48,0x1F4D},{0x1F50,0x1F57},{0x1F5F,0x1F7D},{0x1F80,0x1FB4},{0x1FB6,0x1FC4},{0x1FC6,0x1FD3},{0x1FD6,0x1FDB},{0x1FDD,0x1FEF},{0x1FF2,0x1FF4},{0x1FF6,0x1FFE},{0x10140,0x1018E},{0x1D200,0x1D245}};
        static const JsRegexRange mongolian[] = {{0x1804,0x1804},{0x1800,0x1801},{0x1806,0x1819},{0x1820,0x1878},{0x1880,0x18AA},{0x11660,0x1166C}};
        static const JsRegexRange malayalam[] = {{0xD00,0xD0C},{0xD0E,0xD10},{0xD12,0xD44},{0xD46,0xD48},{0xD4A,0xD4F},{0xD54,0xD63},{0xD66,0xD7F}};
        static const JsRegexRange lisu[] = {{0x11FB0,0x11FB0},{0xA4D0,0xA4FF}};
        static const JsRegexRange lao[] = {{0xE84,0xE84},{0xEA5,0xEA5},{0xEC6,0xEC6},{0xE81,0xE82},{0xE86,0xE8A},{0xE8C,0xEA3},{0xEA7,0xEBD},{0xEC0,0xEC4},{0xEC8,0xECE},{0xED0,0xED9},{0xEDC,0xEDF}};
        static const JsRegexRange katakana[] = {{0x1B000,0x1B000},{0x1B155,0x1B155},{0x30A1,0x30FA},{0x30FD,0x30FF},{0x31F0,0x31FF},{0x32D0,0x32FE},{0x3300,0x3357},{0xFF66,0xFF6F},{0xFF71,0xFF9D},{0x1AFF0,0x1AFF3},{0x1AFF5,0x1AFFB},{0x1AFFD,0x1AFFE},{0x1B120,0x1B122},{0x1B164,0x1B167}};
        static const JsRegexRange newa[] = {{0x11400,0x1145B},{0x1145D,0x11461}};
        static const JsRegexRange oriya[] = {{0xB01,0xB03},{0xB05,0xB0C},{0xB0F,0xB10},{0xB13,0xB28},{0xB2A,0xB30},{0xB32,0xB33},{0xB35,0xB39},{0xB3C,0xB44},{0xB47,0xB48},{0xB4B,0xB4D},{0xB55,0xB57},{0xB5C,0xB5D},{0xB5F,0xB63},{0xB66,0xB77}};
        static const JsRegexRange modi[] = {{0x11600,0x11644},{0x11650,0x11659}};
        const JsRegexRange* ranges = NULL;
        int count = 0;
        switch (kind - JS_REGEX_PROP_SCRIPT_BASE) {
        case 1: ranges = bengali; count = sizeof(bengali) / sizeof(bengali[0]); break;
        case 2: ranges = bopomofo; count = sizeof(bopomofo) / sizeof(bopomofo[0]); break;
        case 3: ranges = cham; count = sizeof(cham) / sizeof(cham[0]); break;
        case 4: ranges = devanagari; count = sizeof(devanagari) / sizeof(devanagari[0]); break;
        case 5: ranges = ethiopic; count = sizeof(ethiopic) / sizeof(ethiopic[0]); break;
        case 6: ranges = georgian; count = sizeof(georgian) / sizeof(georgian[0]); break;
        case 7: ranges = greek; count = sizeof(greek) / sizeof(greek[0]); break;
        case 8: ranges = gujarati; count = sizeof(gujarati) / sizeof(gujarati[0]); break;
        case 9: ranges = gurmukhi; count = sizeof(gurmukhi) / sizeof(gurmukhi[0]); break;
        case 10: return js_regexp_is_han_cp((uint32_t)cp);
        case 11: ranges = hiragana; count = sizeof(hiragana) / sizeof(hiragana[0]); break;
        case 12: ranges = inherited; count = sizeof(inherited) / sizeof(inherited[0]); break;
        case 13: ranges = kannada; count = sizeof(kannada) / sizeof(kannada[0]); break;
        case 14: ranges = khmer; count = sizeof(khmer) / sizeof(khmer[0]); break;
        case 15: ranges = sinhala; count = sizeof(sinhala) / sizeof(sinhala[0]); break;
        case 16: ranges = tamil; count = sizeof(tamil) / sizeof(tamil[0]); break;
        case 17: ranges = telugu; count = sizeof(telugu) / sizeof(telugu[0]); break;
        case 18: ranges = thai; count = sizeof(thai) / sizeof(thai[0]); break;
        case 19: ranges = tibetan; count = sizeof(tibetan) / sizeof(tibetan[0]); break;
        case 20: ranges = toto; count = sizeof(toto) / sizeof(toto[0]); break;
        case 21: ranges = ahom; count = sizeof(ahom) / sizeof(ahom[0]); break;
        case 22: ranges = greek_ext; count = sizeof(greek_ext) / sizeof(greek_ext[0]); break;
        case 23: ranges = mongolian; count = sizeof(mongolian) / sizeof(mongolian[0]); break;
        case 24: ranges = malayalam; count = sizeof(malayalam) / sizeof(malayalam[0]); break;
        case 25: ranges = lisu; count = sizeof(lisu) / sizeof(lisu[0]); break;
        case 26: ranges = lao; count = sizeof(lao) / sizeof(lao[0]); break;
        case 27: ranges = katakana; count = sizeof(katakana) / sizeof(katakana[0]); break;
        case 28: ranges = newa; count = sizeof(newa) / sizeof(newa[0]); break;
        case 29: ranges = oriya; count = sizeof(oriya) / sizeof(oriya[0]); break;
        case 30: ranges = modi; count = sizeof(modi) / sizeof(modi[0]); break;
        default: return false;
        }
        return js_regex_range_contains(ranges, count, cp);
    }
    return false;
}

static bool js_regex_match_special_property(int special_kind, const char* input, int input_len,
                                            int start_pos, re2::StringPiece* matches, int num_groups) {
    if (!input || input_len <= 0 || start_pos < 0 || start_pos > input_len) {
        return false;
    }
    bool search_mode = false;
    int raw_kind = special_kind;
    if (raw_kind >= JS_REGEX_PROP_SEARCH_MODE) {
        search_mode = true;
        raw_kind -= JS_REGEX_PROP_SEARCH_MODE;
    } else if (raw_kind <= -JS_REGEX_PROP_SEARCH_MODE) {
        search_mode = true;
        raw_kind += JS_REGEX_PROP_SEARCH_MODE;
    }
    bool negate = raw_kind < 0;
    int kind = negate ? -raw_kind : raw_kind;

    if (search_mode) {
        // A bare property/class escape searches from lastIndex.  Its boolean
        // fast path already has this behavior; exec must retain the matched
        // code-point span for the shared RegExp protocol.
        int pos = start_pos;
        while (pos < input_len) {
            int candidate = pos;
            int cp = js_regex_decode_utf8_permissive(input, input_len, &pos);
            bool contains = js_regex_special_property_contains(kind, cp);
            if (negate ? !contains : contains) {
                if (num_groups > 0) {
                    matches[0] = re2::StringPiece(input + candidate,
                        pos - candidate);
                }
                return true;
            }
        }
        return false;
    }

    if (start_pos != 0) return false;
    int pos = 0;
    while (pos < input_len) {
        int cp = js_regex_decode_utf8_permissive(input, input_len, &pos);
        bool contains = js_regex_special_property_contains(kind, cp);
        if (negate ? contains : !contains) return false;
    }
    if (num_groups > 0) matches[0] = re2::StringPiece(input, input_len);
    return true;
}

// Permanent RE2 compilation cache — survives pool/batch resets within a process.
// Keyed by FNV-1a content hash of pattern+flags. Only caches direct patterns.
// Eliminates repeated recompilation of huge regex literals (e.g. UnicodeIDStart/Continue)
// across test boundaries in batch mode.
struct Re2PermanentEntry {
    re2::RE2* re2;              // new-allocated, never freed
    bool global, ignore_case, multiline, sticky, dot_all, has_unicode;
    bool has_unicode_sets;      // Js54: /v flag
    bool has_indices;
    char* canonical_flags;      // new-allocated, never freed
    int canonical_flags_len;
    int source_len;             // length check for collision detection
};
typedef std::unordered_map<uint64_t, Re2PermanentEntry> JsRegexPermanentCache;

static JsRegexPermanentCache* js_regex_permanent_cache_get(bool create) {
    if (!js_active_runtime_state) return NULL;
    JsRegexPermanentCache* cache =
        (JsRegexPermanentCache*)js_runtime_state.regex_permanent_cache;
    if (!cache && create) {
        cache = new JsRegexPermanentCache();
        js_runtime_state.regex_permanent_cache = cache;
    }
    return cache;
}

#define g_re2_permanent_cache (*js_regex_permanent_cache_get(true))

static bool js_regex_permanent_cache_contains_re2(re2::RE2* re) {
    if (!re) return false;
    JsRegexPermanentCache* cache = js_regex_permanent_cache_get(false);
    if (!cache) return false;
    for (auto it = cache->begin(); it != cache->end(); ++it) {
        if (it->second.re2 == re) return true;
    }
    return false;
}

extern "C" void js_runtime_regex_cache_destroy_context(JsRuntimeState* state) {
    if (!state) return;
    JsRegexCompileCache* compile_cache =
        (JsRegexCompileCache*)state->regex_compile_cache;
    if (compile_cache) {
        for (auto it = compile_cache->begin(); it != compile_cache->end(); ++it) {
            js_regex_cache_entry_release_native(&it->second);
        }
        delete compile_cache;
        state->regex_compile_cache = NULL;
    }
    JsRegexPermanentCache* permanent_cache =
        (JsRegexPermanentCache*)state->regex_permanent_cache;
    if (permanent_cache) {
        for (auto it = permanent_cache->begin(); it != permanent_cache->end(); ++it) {
            delete it->second.re2;
            delete[] it->second.canonical_flags;
        }
        delete permanent_cache;
        state->regex_permanent_cache = NULL;
    }
}

// Content-based hash for permanent cache — valid across batch resets (uses string content, not pointers)
static inline uint64_t js_regex_content_hash(const char* pat, int plen, const char* flg, int flen) {
    uint64_t h = hash_fnv1a_64_extend(HASH_FNV1A_64_OFFSET_BASIS, pat,
        plen > 0 ? (size_t)plen : 0);
    h ^= 0xFFFFFFFFFFFFFFFFULL; // separator
    return hash_fnv1a_64_extend(h, flg, flen > 0 ? (size_t)flen : 0);
}

// Helper: get the correct number of capturing groups for output.
static int js_regex_num_groups(JsRegexData* rd) {
    if (rd->special_property_kind != 0) return 1;
    if (rd->simple_class.kind != JS_REGEX_SIMPLE_CLASS_NONE) return 1;
    if (rd->literal_fast) return 1;
    if (rd->bt) return js_bt_group_count(rd->bt) + 1; // +1 for full match
    return rd->re2->NumberOfCapturingGroups() + 1;
}

enum JsRegexMatchResult {
    JS_REGEX_MATCH_NO_MATCH = 0,
    JS_REGEX_MATCH_FOUND = 1,
    JS_REGEX_MATCH_RESOURCE_ERROR = -1,
};

// Match with the backtracker for routed patterns, otherwise direct RE2.
// Resource exhaustion remains distinct from no match so callers do not lie about results.
static JsRegexMatchResult js_regex_match_internal(JsRegexData* rd, const char* input, int input_len,
                                                   int start_pos, re2::RE2::Anchor anchor,
                                                   re2::StringPiece* matches, int num_groups) {
    if (rd->special_property_kind != 0) {
        return js_regex_match_special_property(rd->special_property_kind, input, input_len,
                                               start_pos, matches, num_groups) ?
            JS_REGEX_MATCH_FOUND : JS_REGEX_MATCH_NO_MATCH;
    }
    if (rd->simple_class.kind != JS_REGEX_SIMPLE_CLASS_NONE) {
        int start = 0, end = 0;
        if (!js_regex_match_simple_class(&rd->simple_class, input, input_len, start_pos,
                anchor == re2::RE2::ANCHOR_START, &start, &end)) return JS_REGEX_MATCH_NO_MATCH;
        if (num_groups > 0) matches[0] = re2::StringPiece(input + start, end - start);
        return JS_REGEX_MATCH_FOUND;
    }
    if (rd->literal_fast) {
        if (start_pos < 0 || start_pos > input_len) return JS_REGEX_MATCH_NO_MATCH;
        int pat_len = rd->literal_pattern_len;
        const char* found = NULL;
        if (anchor == re2::RE2::ANCHOR_START) {
            if (start_pos + pat_len <= input_len &&
                memcmp(input + start_pos, rd->literal_pattern, pat_len) == 0) {
                found = input + start_pos;
            }
        } else {
            // one candidate scan instead of memcmp at every position (the loop
            // T28-5 removed from Lambda's split/replace/find)
            size_t at = str_find(input + start_pos, (size_t)(input_len - start_pos),
                                 rd->literal_pattern, (size_t)pat_len);
            if (at != STR_NPOS) found = input + start_pos + at;
        }
        if (!found) return JS_REGEX_MATCH_NO_MATCH;
        if (num_groups > 0) matches[0] = re2::StringPiece(found, pat_len);
        return JS_REGEX_MATCH_FOUND;
    }
    if (rd->bt) {
        // spec backtracking matcher for backref / hard-lookbehind patterns
        JsRegexScratch<int> starts_buf(num_groups), ends_buf(num_groups);
        int* starts = starts_buf.slots; int* ends = ends_buf.slots;
        bool anchor_start = (anchor == re2::RE2::ANCHOR_START);
        int result = js_bt_exec(rd->bt, input, input_len, start_pos, anchor_start,
                                starts, ends, num_groups);
        if (result == JS_BT_EXEC_RESOURCE_EXHAUSTED ||
            result == JS_BT_EXEC_ALLOCATION_FAILURE) return JS_REGEX_MATCH_RESOURCE_ERROR;
        if (result != JS_BT_EXEC_MATCH) return JS_REGEX_MATCH_NO_MATCH;
        for (int i = 0; i < num_groups; i++) {
            if (starts[i] >= 0 && ends[i] >= starts[i]) {
                matches[i] = re2::StringPiece(input + starts[i], ends[i] - starts[i]);
            } else {
                matches[i] = re2::StringPiece();
            }
        }
        return JS_REGEX_MATCH_FOUND;
    }
    // direct RE2 match (the routing scan already excluded assertions)
    return rd->re2->Match(re2::StringPiece(input, input_len), start_pos, input_len,
                          anchor, matches, num_groups) ?
        JS_REGEX_MATCH_FOUND : JS_REGEX_MATCH_NO_MATCH;
}

static bool js_regex_pattern_group_is_capturing(const std::string& pattern, int pos) {
    if (pos < 0 || pos >= (int)pattern.size() || pattern[pos] != '(') return false;
    if (pos + 1 >= (int)pattern.size()) return false;
    if (pattern[pos + 1] != '?') return true;
    if (pos + 3 < (int)pattern.size() && pattern[pos + 1] == '?' &&
        pattern[pos + 2] == '<' && pattern[pos + 3] != '=' && pattern[pos + 3] != '!') {
        return true;
    }
    if (pos + 4 < (int)pattern.size() && pattern[pos + 1] == '?' &&
        pattern[pos + 2] == 'P' && pattern[pos + 3] == '<') {
        return true;
    }
    return false;
}

static bool js_regex_pattern_has_quantifier_after(const std::string& pattern, int pos) {
    if (pos < 0 || pos >= (int)pattern.size()) return false;
    char ch = pattern[pos];
    return ch == '*' || ch == '+' || ch == '?' || ch == '{';
}

static void js_regex_reset_stale_repeated_captures(JsRegexData* rd,
        re2::StringPiece* matches, int num_groups) {
    if (!rd || !rd->re2 || num_groups <= 1) return;
    const std::string& pattern = rd->re2->pattern();
    if (pattern.empty()) return;

    struct RegexGroupInfo {
        int parent;
        bool repeated;
    };
    if (pattern.size() >= (size_t)INT_MAX || num_groups <= 1) return;
    int group_capacity = num_groups;
    int stack_capacity = (int)pattern.size() + 1;
    // Group facts and nesting positions use the same growable scratch carrier.
    // The former paired 256-slot arrays stopped clearing a late repeated child.
    JsRegexScratch<RegexGroupInfo> groups_buf(group_capacity);
    JsRegexScratch<int> stack_buf(stack_capacity);
    if (groups_buf.count != group_capacity || stack_buf.count != stack_capacity) {
        log_error("js-regex repeated-capture analysis: cannot retain pattern facts");
        return;
    }
    RegexGroupInfo* groups = groups_buf.slots;
    int* stack = stack_buf.slots;
    for (int i = 0; i < group_capacity; i++) {
        groups[i].parent = 0;
        groups[i].repeated = false;
    }
    int stack_depth = 0;
    int group_count = 0;
    bool in_class = false;

    for (int i = 0; i < (int)pattern.size(); i++) {
        char ch = pattern[i];
        if (ch == '\\' && i + 1 < (int)pattern.size()) {
            i++;
            continue;
        }
        if (ch == '[' && !in_class) {
            in_class = true;
            continue;
        }
        if (ch == ']' && in_class) {
            in_class = false;
            continue;
        }
        if (in_class) continue;

        if (ch == '(') {
            int idx = 0;
            if (js_regex_pattern_group_is_capturing(pattern, i)) {
                if (group_count + 1 >= group_capacity ||
                        stack_depth >= stack_capacity) {
                    log_error("js-regex repeated-capture analysis: pattern facts exceed capacity");
                    return;
                }
                group_count++;
                idx = group_count;
                groups[idx].parent = stack_depth > 0 ? stack[stack_depth - 1] : 0;
                groups[idx].repeated = false;
            }
            if (stack_depth >= stack_capacity) {
                log_error("js-regex repeated-capture analysis: nesting exceeds capacity");
                return;
            }
            stack[stack_depth++] = idx;
        } else if (ch == ')' && stack_depth > 0) {
            int idx = stack[--stack_depth];
            if (idx > 0 && idx < group_capacity) {
                groups[idx].repeated = js_regex_pattern_has_quantifier_after(pattern, i + 1);
            }
        }
    }

    int max_group = group_count + 1;
    if (max_group > num_groups) max_group = num_groups;
    for (int parent = 1; parent < max_group; parent++) {
        if (!groups[parent].repeated || !matches[parent].data()) continue;
        const char* parent_start = matches[parent].data();
        const char* parent_end = parent_start + matches[parent].size();
        for (int child = 1; child < max_group; child++) {
            if (child == parent || !matches[child].data()) continue;
            int ancestor = groups[child].parent;
            bool inside_parent = false;
            while (ancestor > 0 && ancestor < group_capacity) {
                if (ancestor == parent) {
                    inside_parent = true;
                    break;
                }
                ancestor = groups[ancestor].parent;
            }
            if (!inside_parent) continue;
            const char* child_start = matches[child].data();
            const char* child_end = child_start + matches[child].size();
            if (child_start < parent_start || child_end > parent_end) {
                matches[child] = re2::StringPiece();
            }
        }
    }
}

static bool js_regex_try_make_literal_fast(const char* pattern, int pattern_len,
                                           const char* flags, int flags_len,
                                           char** literal_out, int* literal_len_out) {
    if (literal_out) *literal_out = NULL;
    if (literal_len_out) *literal_len_out = 0;
    if (!pattern || pattern_len <= 0 || !literal_out || !literal_len_out) return false;
    for (int i = 0; i < flags_len; i++) {
        char f = flags[i];
        if (f != 'g' && f != 'y') return false;
    }
    char* literal = (char*)pool_calloc(js_input->pool, pattern_len + 1);
    int literal_len = 0;
    for (int i = 0; i < pattern_len; i++) {
        unsigned char c = (unsigned char)pattern[i];
        if (c < 0x20 || c == 0x7F) return false;
        if (c == '\\') {
            if (i + 1 >= pattern_len) return false;
            unsigned char next = (unsigned char)pattern[++i];
            if (next < 0x20 || next == 0x7F) return false;
            if (next < 0x80) {
                switch (next) {
                case '0': case '1': case '2': case '3': case '4':
                case '5': case '6': case '7': case '8': case '9':
                case 'b': case 'B': case 'c': case 'd': case 'D':
                case 'f': case 'k': case 'n': case 'p': case 'P':
                case 'r': case 's': case 'S': case 't': case 'u':
                case 'v': case 'w': case 'W': case 'x':
                    return false;
                default:
                    literal[literal_len++] = (char)next;
                    continue;
                }
            }
            literal[literal_len++] = (char)next;
            while (i + 1 < pattern_len && (((unsigned char)pattern[i + 1] & 0xC0) == 0x80)) {
                literal[literal_len++] = pattern[++i];
            }
            continue;
        }
        switch (c) {
        case '^': case '$': case '.': case '*': case '+': case '?':
        case '(': case ')': case '[': case ']': case '{': case '}': case '|':
            return false;
        default:
            literal[literal_len++] = (char)c;
            break;
        }
    }
    literal[literal_len] = '\0';
    *literal_out = literal;
    *literal_len_out = literal_len;
    return true;
}

static bool js_regex_re2_group_name_needs_alias(const char* name, int name_len) {
    if (!name || name_len <= 0) return true;
    unsigned char first = (unsigned char)name[0];
    if (first < 0x80 && !((first >= 'A' && first <= 'Z') ||
                          (first >= 'a' && first <= 'z') ||
                          first == '_')) {
        return true;
    }
    for (int i = 0; i < name_len; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (ch < 0x80 && !((ch >= 'A' && ch <= 'Z') ||
                           (ch >= 'a' && ch <= 'z') ||
                           (ch >= '0' && ch <= '9') ||
                           ch == '_')) {
            return true;
        }
        // ZWNJ (U+200C, E2 80 8C) and ZWJ (U+200D, E2 80 8D) are valid in JS
        // IdentifierPart but RE2 rejects them in capture names — force an alias.
        if (ch == 0xE2 && i + 2 < name_len &&
            (unsigned char)name[i + 1] == 0x80 &&
            ((unsigned char)name[i + 2] == 0x8C || (unsigned char)name[i + 2] == 0x8D)) {
            return true;
        }
    }
    return false;
}

static bool js_regex_pattern_has_re2_name_alias(const char* pattern, int pattern_len) {
    if (!pattern || pattern_len <= 0) return false;
    bool in_class = false;
    for (int i = 0; i + 3 < pattern_len; i++) {
        unsigned char ch = (unsigned char)pattern[i];
        if (ch == '\\') { i++; continue; }
        if (ch == '[') { in_class = true; continue; }
        if (ch == ']' && in_class) { in_class = false; continue; }
        if (in_class || ch != '(' || pattern[i + 1] != '?' || pattern[i + 2] != '<') continue;
        if (pattern[i + 3] == '=' || pattern[i + 3] == '!') continue;
        int name_start = i + 3;
        int name_end = name_start;
        while (name_end < pattern_len && pattern[name_end] != '>') name_end++;
        if (name_end >= pattern_len) return false;
        if (js_regex_re2_group_name_needs_alias(pattern + name_start, name_end - name_start)) return true;
        i = name_end;
    }
    return false;
}

static bool js_regex_pattern_has_surrogate_unit(const char* pattern, int pattern_len) {
    if (!pattern || pattern_len <= 0) return false;
    for (int i = 0; i < pattern_len; i++) {
        unsigned char ch = (unsigned char)pattern[i];
        if (ch == 0xED && i + 2 < pattern_len) {
            unsigned char b1 = (unsigned char)pattern[i + 1];
            unsigned char b2 = (unsigned char)pattern[i + 2];
            if (b1 >= 0xA0 && b1 <= 0xBF && b2 >= 0x80 && b2 <= 0xBF) return true;
        }
        if (ch != '\\') continue;
        if (i + 1 < pattern_len && pattern[i + 1] == '\\') { i++; continue; }
        if (i + 5 >= pattern_len || pattern[i + 1] != 'u') continue;
        int value = 0;
        bool all_hex = true;
        for (int j = i + 2; j < i + 6; j++) {
            int hv = str_hex_val(pattern[j]);
            if (hv < 0) { all_hex = false; break; }
            value = (value << 4) | hv;
        }
        if (all_hex && value >= 0xD800 && value <= 0xDFFF) return true;
        i++;
    }
    return false;
}

static bool js_regex_pattern_has_dot_atom(const char* pattern, int pattern_len) {
    if (!pattern || pattern_len <= 0) return false;
    bool in_class = false;
    for (int i = 0; i < pattern_len; i++) {
        unsigned char ch = (unsigned char)pattern[i];
        if (ch == '\\') {
            if (i + 1 < pattern_len) i++;
            continue;
        }
        if (ch == '[' && !in_class) {
            in_class = true;
            continue;
        }
        if (ch == ']' && in_class) {
            in_class = false;
            continue;
        }
        if (ch == '.' && !in_class) return true;
    }
    return false;
}

static const char* js_regex_original_group_name(JsRegexData* rd, const char* re2_name,
                                                int re2_len, int* out_len) {
    if (out_len) *out_len = re2_len;
    if (!rd || !re2_name || rd->named_alias_count <= 0) return re2_name;
    for (int i = 0; i < rd->named_alias_count; i++) {
        const JsRegexNameAlias* alias = &rd->named_aliases[i];
        if (alias->re2_len == re2_len &&
            memcmp(alias->re2_name, re2_name, re2_len) == 0) {
            if (out_len) *out_len = alias->js_len;
            return alias->js_name;
        }
    }
    return re2_name;
}

static Item js_try_fast_replace_non_whitespace(Item regex, Item str, Item replacement,
                                               JsRegexData* rd, bool replacement_is_func);
static String* js_regex_escape_source(const char* source, int source_len);

// v90: Get RegExp.prototype for setting __proto__ on regex instances
Item js_get_regexp_prototype() {
    Item ctor = js_get_constructor(js_name_item("RegExp", 6));
    if (get_type_id(ctor) == LMD_TYPE_FUNC) {
        return js_get_name_key(ctor, "prototype", 9);
    }
    return ItemNull;
}

static void js_regex_put_fresh(Item obj, const char* key, int key_len, Item value) {
    if (get_type_id(obj) != LMD_TYPE_MAP || !obj.map || !js_input) return;
    map_put_heap(obj.map, heap_create_name(key, key_len), value, js_input);
}

static Item js_new_regexp_carrier(TypeMap* type) {
    JsRegExpMapCarrier* carrier = (JsRegExpMapCarrier*)heap_calloc(
        sizeof(JsRegExpMapCarrier), LMD_TYPE_MAP);
    if (!carrier || !type) return ItemError;
    carrier->base.type_id = LMD_TYPE_MAP;
    carrier->base.map_kind = MAP_KIND_REGEXP;
    carrier->base.type = type;
    carrier->base.data = NULL;
    carrier->base.data_cap = 0;
    carrier->payload = NULL;
    carrier->virtual_property_overrides = 0;
    RootFrame roots(1);
    Rooted<Item> carrier_root(roots, (Item){.map = &carrier->base});
    int data_cap = js_typemap_storage_capacity(type);
    if (data_cap < 0) return ItemError;
    void* data = heap_data_calloc(data_cap);
    Map* rooted_map = carrier_root.get().map;
    if (!data || !rooted_map) return ItemError;
    // cached RegExp shapes already contain fixed slots; the carrier must own
    // a matching data zone before fn_map_set writes the first initialized slot.
    rooted_map->data = data;
    rooted_map->data_cap = data_cap;
    return carrier_root.get();
}

static Item js_new_dynamic_regexp_object(bool* uses_cached_shape) {
    if (uses_cached_shape) *uses_cached_shape = false;
    TypeMap* cached_shape = (TypeMap*)g_regex_instance_shape;
    TypeMap* type = cached_shape && typemap_ptr_is_plausible(cached_shape)
        ? cached_shape : js_object_type_for_class(JS_CLASS_REGEXP);
    if (cached_shape && typemap_ptr_is_plausible(cached_shape)) {
        if (uses_cached_shape) *uses_cached_shape = true;
    }
    return js_new_regexp_carrier(type);
}

static Item js_new_regexp_instance(bool dynamic_instance, bool* uses_cached_shape) {
    if (dynamic_instance) return js_new_dynamic_regexp_object(uses_cached_shape);
    if (uses_cached_shape) *uses_cached_shape = false;
    return js_new_regexp_carrier(js_object_type_for_class(JS_CLASS_REGEXP));
}

static void js_regex_publish_instance_shape(Item obj) {
    if (g_regex_instance_shape || get_type_id(obj) != LMD_TYPE_MAP || !obj.map) return;
    TypeMap* shape = (TypeMap*)obj.map->type;
    if (!shape || !typemap_ptr_is_plausible(shape) || shape == &EmptyMap) return;
    // The first instance carries the final field types and descriptors.
    // Publishing only this sealed layout prevents later instances from
    // cloning pool-owned shape metadata while their slots are initialized.
    shape->is_private_clone = false;
    shape->is_shared_constructor_shape = true;
    shape->is_transition_shared_shape = false;
    g_regex_instance_shape = shape;
}

static void js_regex_initialize_own_property(Item obj, Item key, Item value,
        bool uses_cached_shape) {
    // Construction publishes no observable receiver until all standard own
    // fields exist. Direct storage avoids treating those fields as user
    // overrides of RegExp.prototype's virtual accessors (D7.2.2).
    if (uses_cached_shape) {
        fn_map_set(obj, key, value);
        return;
    }
    js_define_own_key_storage(obj, key, value);
}

static void js_regex_set_cached_property(Item obj, const char* key, int key_len,
        Item value, bool writable, bool configurable, bool dynamic_instance,
        bool uses_cached_shape) {
    RootFrame roots(2);
    Rooted<Item> object_root(roots, obj);
    Rooted<Item> key_root(roots, js_name_item(key, key_len));
    if (dynamic_instance) {
        js_regex_initialize_own_property(object_root.get(), key_root.get(), value,
            uses_cached_shape);
    } else {
        js_regex_put_fresh(object_root.get(), key, key_len, value);
    }
    if (dynamic_instance && uses_cached_shape) return;
    // The cached-literal path used to create the visible descriptors lazily,
    // so every eval rebuilt a private shape.  Dynamic literals share the same
    // spec descriptors as the general RegExp constructor before publication.
    if (dynamic_instance && !writable) {
        js_mark_non_writable(object_root.get(), key_root.get());
    }
    js_mark_non_enumerable(object_root.get(), key_root.get());
    if (!configurable) js_mark_non_configurable(object_root.get(), key_root.get());
}

static Item js_regex_build_object(JsRegexData* rd, bool dynamic_instance,
        const char* source, int source_len, const char* canonical_flags,
        int flags_len, bool dot_all, bool has_unicode_sets,
        const char* original_flags, int original_flags_len) {
    RootFrame roots(4);
    bool uses_cached_shape = false;
    Rooted<Item> regex_obj_root(roots,
        js_new_regexp_instance(dynamic_instance, &uses_cached_shape));
    JsRegExpMapCarrier* carrier = (JsRegExpMapCarrier*)regex_obj_root.get().map;
    carrier->payload = rd;
    // js_create_regex[_literal] already copied both original spans into the Input pool.
    carrier->original_source = source;
    carrier->original_source_len = source_len;
    carrier->original_flags = original_flags;
    carrier->original_flags_len = original_flags_len;
    // Property construction can collect; retain the receiver and both values
    // instead of reusing a stale pre-collection map address (D6.3).
    Rooted<Item> source_root(roots, (Item){.item = s2it(js_regex_escape_source(
        source, source_len))});
    Rooted<Item> flags_root(roots, js_name_item(canonical_flags, flags_len));
    js_regex_set_cached_property(regex_obj_root.get(), "source", 6,
        source_root.get(), false, true,
        dynamic_instance, uses_cached_shape);
    js_regex_set_cached_property(regex_obj_root.get(), "flags", 5,
        flags_root.get(), false, true,
        dynamic_instance, uses_cached_shape);
    js_regex_set_cached_property(regex_obj_root.get(), "global", 6,
        (Item){.item = b2it(rd->global ? BOOL_TRUE : BOOL_FALSE)}, false, true,
        dynamic_instance, uses_cached_shape);
    js_regex_set_cached_property(regex_obj_root.get(), "ignoreCase", 10,
        (Item){.item = b2it(rd->ignore_case ? BOOL_TRUE : BOOL_FALSE)}, false, true,
        dynamic_instance, uses_cached_shape);
    js_regex_set_cached_property(regex_obj_root.get(), "multiline", 9,
        (Item){.item = b2it(rd->multiline ? BOOL_TRUE : BOOL_FALSE)}, false, true,
        dynamic_instance, uses_cached_shape);
    js_regex_set_cached_property(regex_obj_root.get(), "dotAll", 6,
        (Item){.item = b2it(dot_all ? BOOL_TRUE : BOOL_FALSE)}, false, true,
        dynamic_instance, uses_cached_shape);
    // Per ES §22.2.5.6: .unicode is true only when the `u` flag was set.
    // /v sets .unicodeSets but NOT .unicode.
    bool js_unicode = rd->unicode && !has_unicode_sets;
    js_regex_set_cached_property(regex_obj_root.get(), "unicode", 7,
        (Item){.item = b2it(js_unicode ? BOOL_TRUE : BOOL_FALSE)}, false, true,
        dynamic_instance, uses_cached_shape);
    js_regex_set_cached_property(regex_obj_root.get(), "unicodeSets", 11,
        (Item){.item = b2it(has_unicode_sets ? BOOL_TRUE : BOOL_FALSE)}, false, true,
        dynamic_instance, uses_cached_shape);
    js_regex_set_cached_property(regex_obj_root.get(), "sticky", 6,
        (Item){.item = b2it(rd->sticky ? BOOL_TRUE : BOOL_FALSE)}, false, true,
        dynamic_instance, uses_cached_shape);
    // Per ES §22.2.3.1 RegExpAlloc: lastIndex is writable, non-enumerable,
    // and non-configurable.
    js_regex_set_cached_property(regex_obj_root.get(), "lastIndex", 9,
        (Item){.item = i2it(0)},
        true, false, dynamic_instance, uses_cached_shape);
    Rooted<Item> regexp_proto_root(roots, js_get_regexp_prototype());
    Item regexp_proto = regexp_proto_root.get();
    if (regexp_proto.item != ItemNull.item) {
        js_set_prototype(regex_obj_root.get(), regexp_proto);
    }
    if (dynamic_instance && !uses_cached_shape) {
        js_regex_publish_instance_shape(regex_obj_root.get());
    }
    return regex_obj_root.get();
}

// Build a JS RegExp object from a cache entry, reusing its compiled payload.
static Item js_regex_build_object_from_cache(const JsRegexCacheEntry& ce,
        bool dynamic_instance, const char* original_flags, int original_flags_len) {
    JsRegexData* rd = ce.rd;
    rd->unicode = ce.has_unicode;
    rd->has_indices = ce.has_indices;
    return js_regex_build_object(rd, dynamic_instance, ce.source, ce.source_len,
        ce.canonical_flags, ce.canonical_flags_len, ce.dot_all, ce.has_unicode_sets,
        original_flags, original_flags_len);
}

static bool js_regex_parse_simple_fast_flags(const char* flags, int flags_len,
                                             char* canonical_flags,
                                             int* canonical_flags_len,
                                             bool* has_indices,
                                             bool* has_unicode) {
    bool seen_d = false;
    bool seen_u = false;
    bool seen_v = false;
    for (int i = 0; i < flags_len; i++) {
        if (flags[i] == 'd') {
            if (seen_d) return false;
            seen_d = true;
        } else if (flags[i] == 'u') {
            if (seen_u) return false;
            seen_u = true;
        } else if (flags[i] == 'v') {
            if (seen_v) return false;
            seen_v = true;
        } else {
            return false;
        }
    }
    if (seen_u && seen_v) return false;
    int len = 0;
    if (seen_d) canonical_flags[len++] = 'd';
    if (seen_u) canonical_flags[len++] = 'u';
    if (seen_v) canonical_flags[len++] = 'v';
    canonical_flags[len] = '\0';
    *canonical_flags_len = len;
    *has_indices = seen_d;
    *has_unicode = seen_u || seen_v;
    return true;
}

static bool js_regex_is_re2_literal_meta(char ch, bool in_class) {
    if (in_class) {
        return ch == '\\' || ch == ']' || ch == '-' || ch == '^';
    }
    switch (ch) {
    case '\\': case '.': case '^': case '$': case '|': case '(': case ')':
    case '[': case ']': case '{': case '}': case '*': case '+': case '?':
        return true;
    default:
        return false;
    }
}

static void js_regex_append_literal_byte(std::string& out, unsigned char ch, bool in_class) {
    if (ch < 0x80 && js_regex_is_re2_literal_meta((char)ch, in_class)) {
        out += '\\';
    }
    out += (char)ch;
}

static int js_regex_utf8_sequence_len(unsigned char ch) {
    if (ch < 0x80) return 1;
    if ((ch & 0xE0) == 0xC0) return 2;
    if ((ch & 0xF0) == 0xE0) return 3;
    if ((ch & 0xF8) == 0xF0) return 4;
    return 1;
}

static int js_regex_append_legacy_literal_escape(std::string& out, const char* pattern,
        int pattern_len, int escaped_pos, bool in_class) {
    if (escaped_pos >= pattern_len) return escaped_pos;
    unsigned char first = (unsigned char)pattern[escaped_pos];
    int len = js_regex_utf8_sequence_len(first);
    if (escaped_pos + len > pattern_len) len = 1;
    for (int j = 0; j < len; j++) {
        js_regex_append_literal_byte(out, (unsigned char)pattern[escaped_pos + j], in_class);
    }
    return escaped_pos + len - 1;
}

static String* js_regex_escape_source(const char* source, int source_len) {
    if (!source || source_len == 0) return heap_create_name("(?:)", 4);
    StrBuf* buf = strbuf_new_cap((size_t)source_len + 8);
    for (int i = 0; i < source_len; i++) {
        unsigned char ch = (unsigned char)source[i];
        if (ch == '/') {
            strbuf_append_str_n(buf, "\\/", 2);
        } else if (ch == '\n') {
            strbuf_append_str_n(buf, "\\n", 2);
        } else if (ch == '\r') {
            strbuf_append_str_n(buf, "\\r", 2);
        } else if (ch == 0xE2 && i + 2 < source_len &&
                   (unsigned char)source[i + 1] == 0x80 &&
                   (unsigned char)source[i + 2] == 0xA8) {
            strbuf_append_str_n(buf, "\\u2028", 6);
            i += 2;
        } else if (ch == 0xE2 && i + 2 < source_len &&
                   (unsigned char)source[i + 1] == 0x80 &&
                   (unsigned char)source[i + 2] == 0xA9) {
            strbuf_append_str_n(buf, "\\u2029", 6);
            i += 2;
        } else {
            strbuf_append_char(buf, source[i]);
        }
    }
    String* escaped = heap_strcpy(buf->str, (int)buf->length);
    strbuf_free(buf);
    return escaped;
}

static bool js_regex_is_legacy_identity_escape(char next) {
    if (next == 'p' || next == 'P') return true;
    if ((next >= 'A' && next <= 'Z') || (next >= 'a' && next <= 'z')) {
        switch (next) {
        case 'b': case 'B': case 'c': case 'd': case 'D': case 'f': case 'n':
        case 'r': case 's': case 'S': case 't': case 'u': case 'v': case 'w':
        case 'W': case 'x':
            return false;
        default:
            return true;
        }
    }
    return (unsigned char)next >= 0x80;
}

static int js_regex_count_capture_groups_before(const char* pattern, int pattern_len, int limit) {
    int count = 0;
    int bracket_depth = 0;
    for (int pos = 0; pos < limit && pos < pattern_len; pos++) {
        if (pattern[pos] == '\\' && pos + 1 < limit) { pos++; continue; }
        if (pattern[pos] == '[') {
            bracket_depth++;
            continue;
        }
        if (pattern[pos] == ']' && bracket_depth > 0) {
            bracket_depth--;
            continue;
        }
        if (bracket_depth > 0 || pattern[pos] != '(' || pos + 1 >= limit) continue;
        if (pattern[pos + 1] != '?') {
            count++;
        } else if (pos + 3 < limit && pattern[pos + 2] == '<' &&
                   pattern[pos + 3] != '=' && pattern[pos + 3] != '!') {
            count++;
        } else if (pos + 4 < limit && pattern[pos + 2] == 'P' && pattern[pos + 3] == '<') {
            count++;
        }
    }
    return count;
}

static bool js_regex_is_class_escape_shorthand(char ch) {
    return ch == 'd' || ch == 'D' || ch == 's' || ch == 'S' || ch == 'w' || ch == 'W';
}

static int js_regex_append_legacy_octal_escape(std::string& out, const char* pattern,
        int pattern_len, int digit_pos) {
    if (digit_pos >= pattern_len) return digit_pos;
    char first = pattern[digit_pos];
    if (first < '0' || first > '7') return digit_pos;

    int value = first - '0';
    int last = digit_pos;
    int max_extra = (first >= '0' && first <= '3') ? 2 : 1;
    for (int k = 0; k < max_extra && last + 1 < pattern_len; k++) {
        char ch = pattern[last + 1];
        if (ch < '0' || ch > '7') break;
        value = (value << 3) + (ch - '0');
        last++;
    }

    char buf[16];
    snprintf(buf, sizeof(buf), "\\x{%X}", value);
    out += buf;
    return last;
}

// Validate that every named-group identifier in the (already name-decoded) pattern
// is a valid ECMAScript IdentifierName (first code point ID_Start, rest
// ID_Continue, plus $ _ ZWNJ ZWJ). Only names containing a non-ASCII code point
// are checked: ASCII names are validated by RE2, but RE2's unicode name rules
// differ from JS (it accepts e.g. 𝟚 as a start char and emoji). Returns false on
// the first invalid name so the caller can throw a SyntaxError.
static bool js_regex_named_groups_valid(const char* pat, int len) {
    bool in_class = false;
    int i = 0;
    while (i < len) {
        char c = pat[i];
        if (c == '\\') { i += 2; continue; }
        if (c == '[') { in_class = true; i++; continue; }
        if (c == ']' && in_class) { in_class = false; i++; continue; }
        if (!in_class && c == '(' && i + 2 < len && pat[i + 1] == '?' && pat[i + 2] == '<' &&
            !(i + 3 < len && (pat[i + 3] == '=' || pat[i + 3] == '!'))) {
            int name_start = i + 3;
            int j = name_start;
            while (j < len && pat[j] != '>') j++;
            bool has_non_ascii = false;
            for (int k = name_start; k < j; k++) {
                if ((unsigned char)pat[k] >= 0x80) { has_non_ascii = true; break; }
            }
            if (has_non_ascii) {
                int k = name_start;
                bool first = true;
                while (k < j) {
                    uint32_t cp = 0;
                    int adv = utf8_decode(pat + k, j - k, &cp);
                    if (adv <= 0) return false;
                    if (first) { if (!js_unicode_id_is_start(cp)) return false; first = false; }
                    else if (!js_unicode_id_is_continue(cp)) return false;
                    k += adv;
                }
            }
            i = j;
            continue;
        }
        i++;
    }
    return true;
}

// JS regexp case-folding fixups for the gap between RE2's folding and the spec's
// Canonicalize. RE2 (?i) uses Unicode full case folding, which (a) fails to fold
// certain characters whose simple/common fold differs from their full fold
// (e.g. U+0390 ↔ U+1FD3, the ﬅ/ﬆ ligatures) — these "underfold" cases — and
// (b) folds the two non-ASCII characters that simple-fold to ASCII (U+017F→s,
// U+212A→k), which the spec's *non-unicode* Canonicalize must NOT do.
//
// g_iu_fold_expand maps a non-ASCII code point to the other members of its
// simple-fold equivalence group that RE2 won't fold to it. The group key is the
// utf8proc full casefold+canonical decomposition: two code points are JS-`iu`
// equivalent iff their folded/decomposed forms match (verified for the precomposed
// Greek and ligature cases). Only non-ASCII triggers are recorded so ordinary
// ASCII patterns are never rewritten.
// global-ok: I (deterministic Unicode-data table, frozen before use).
// This contains no realm values. uv_once publishes it exactly once; regex
// matching subsequently performs only ordinary immutable map reads.
static std::unordered_map<uint32_t, std::string> g_iu_fold_expand;
static uv_once_t g_iu_fold_once = UV_ONCE_INIT;

static void js_regex_build_iu_fold_table_once() {
    std::unordered_map<std::string, std::vector<uint32_t>> by_fold;
    utf8proc_int32_t buf[16];
    for (uint32_t cp = 0; cp <= 0xFFFF; cp++) {
        if (cp >= 0xD800 && cp <= 0xDFFF) continue;  // surrogate halves
        int bc = 0;
        utf8proc_ssize_t n = utf8proc_decompose_char((utf8proc_int32_t)cp, buf,
            (utf8proc_ssize_t)16,
            (utf8proc_option_t)(UTF8PROC_CASEFOLD | UTF8PROC_DECOMPOSE), &bc);
        if (n <= 0 || n > 16) continue;
        std::string key;
        char tmp[16];
        for (int k = 0; k < n; k++) { snprintf(tmp, sizeof(tmp), "%X,", (unsigned)buf[k]); key += tmp; }
        by_fold[key].push_back(cp);
    }
    for (auto& kv : by_fold) {
        if (kv.second.size() < 2) continue;
        for (uint32_t cp : kv.second) {
            if (cp < 0x80) continue;  // keep RE2 folding for ASCII; expand only exotic chars
            std::string sib;
            char tmp[16];
            for (uint32_t other : kv.second) {
                if (other == cp) continue;
                snprintf(tmp, sizeof(tmp), "\\x{%X}", (unsigned)other);
                sib += tmp;
            }
            if (!sib.empty()) g_iu_fold_expand[cp] = sib;
        }
    }
}

static void js_regex_build_iu_fold_table() {
    uv_once(&g_iu_fold_once, js_regex_build_iu_fold_table_once);
}

// Parse a `\x{HEX}` or `\xHH` escape at pat[i] (pat[i]=='\\'). On success fills
// *cp and *adv (total chars incl. backslash) and returns true.
static bool js_regex_parse_x_escape(const std::string& pat, int i, int n, uint32_t* cp, int* adv) {
    if (i + 1 >= n || pat[i] != '\\' || pat[i + 1] != 'x') return false;
    if (i + 2 < n && pat[i + 2] == '{') {
        int j = i + 3; uint32_t v = 0; int digits = 0;
        while (j < n && pat[j] != '}') {
            int hv = str_hex_val(pat[j]);
            if (hv < 0) return false;
            v = (v << 4) | (uint32_t)hv; digits++; j++;
        }
        if (digits == 0 || j >= n || pat[j] != '}') return false;
        *cp = v; *adv = (j + 1) - i; return true;
    }
    if (i + 3 < n) {
        int h0 = str_hex_val(pat[i + 2]), h1 = str_hex_val(pat[i + 3]);
        if (h0 < 0 || h1 < 0) return false;
        *cp = (uint32_t)((h0 << 4) | h1); *adv = 4; return true;
    }
    return false;
}

// Rewrite `processed_pattern` to bridge the RE2/Canonicalize folding gap (see
// g_iu_fold_expand). Only acts on patterns that actually contain the affected
// characters; everything else is copied verbatim.
static void js_regex_apply_casefold_fixups(std::string& pat, bool has_unicode, bool ignore_case) {
    if (!ignore_case) return;
    if (has_unicode) js_regex_build_iu_fold_table();
    int n = (int)pat.size();
    std::string out;
    out.reserve(pat.size() + 16);
    bool in_class = false;
    bool changed = false;
    bool prev_atom_in_class = false;  // last emitted class token was a literal atom
    bool dash_pending = false;        // a range '-' (atom '-') is awaiting its end atom
    for (int i = 0; i < n; ) {
        char c = pat[i];
        uint32_t cp = 0; int adv = 0; bool is_atom = false;
        if (c == '\\' && i + 1 < n) {
            if (js_regex_parse_x_escape(pat, i, n, &cp, &adv)) {
                is_atom = true;
            } else {
                out += c; out += pat[i + 1]; i += 2;
                if (in_class) { prev_atom_in_class = false; dash_pending = false; }
                continue;
            }
        } else if (c == '[') {
            in_class = true; out += c; i++; prev_atom_in_class = false; dash_pending = false; continue;
        } else if (c == ']' && in_class) {
            in_class = false; out += c; i++; continue;
        } else if (in_class && c == '-' && prev_atom_in_class) {
            // range operator unless it's the final char before ']'
            if (i + 1 < n && pat[i + 1] != ']') dash_pending = true;
            out += c; i++; prev_atom_in_class = false; continue;
        } else if ((unsigned char)c >= 0x80) {
            uint32_t d; int got = utf8_decode(pat.c_str() + i, (size_t)(n - i), &d);
            if (got > 0) { cp = d; adv = got; is_atom = true; }
            else { out += c; i++; continue; }
        } else {
            cp = (uint32_t)(unsigned char)c; adv = 1; is_atom = true;
        }

        if (is_atom) {
            std::string atom = pat.substr(i, adv);
            bool range_member = false;
            if (in_class) {
                if (dash_pending) range_member = true;  // this atom is a range end
                else if (i + adv < n && pat[i + adv] == '-' &&
                         i + adv + 1 < n && pat[i + adv + 1] != ']') range_member = true;  // range start
            }
            if (has_unicode) {
                auto it = (cp >= 0x80) ? g_iu_fold_expand.find(cp) : g_iu_fold_expand.end();
                if (it != g_iu_fold_expand.end() && !range_member) {
                    if (in_class) { out += atom; out += it->second; }
                    else { out += '['; out += atom; out += it->second; out += ']'; }
                    changed = true;
                } else {
                    out += atom;
                }
            } else {
                // non-unicode `i`: U+017F/U+212A must match only themselves, not s/k.
                if ((cp == 0x017F || cp == 0x212A) && !in_class) {
                    out += "(?-i:"; out += atom; out += ')';
                    changed = true;
                } else {
                    out += atom;
                }
            }
            if (in_class) { prev_atom_in_class = true; dash_pending = false; }
            i += adv;
            continue;
        }
        out += c; i++;
    }
    if (changed) pat = std::move(out);
}

struct JsRegexNameAliasList {
    ArrayList* rows = NULL;

    ~JsRegexNameAliasList() {
        if (!rows) return;
        for (int i = 0; i < rows->length; i++) {
            mem_free(arraylist_get(rows, i));
        }
        arraylist_free(rows);
    }

    int count() const {
        return rows ? rows->length : 0;
    }

    const JsRegexNameAlias* at(int index) const {
        return rows ? (const JsRegexNameAlias*)arraylist_get(rows, index) : NULL;
    }

    bool append(char* re2_name, int re2_len, char* js_name, int js_len) {
        if (!rows) rows = arraylist_new(4);
        if (!rows) return false;
        JsRegexNameAlias* row = (JsRegexNameAlias*)mem_calloc(1,
            sizeof(JsRegexNameAlias), MEM_CAT_JS_RUNTIME);
        if (!row) return false;
        row->re2_name = re2_name;
        row->re2_len = re2_len;
        row->js_name = js_name;
        row->js_len = js_len;
        if (!arraylist_append(rows, row)) {
            mem_free(row);
            return false;
        }
        return true;
    }
};

static Item js_create_regex_impl(const char* pattern, int pattern_len,
        const char* flags, int flags_len, bool cache_static_literal) {
    // The compile-cache entry owns a whole JsRegexData payload, not just the
    // immutable matcher. Sharing that payload for medium literals made release
    // builds reuse instance-local matching metadata (lib_moment exposed this as
    // wrong chained date arithmetic). Keep sub-1 KiB literals on the fresh-data
    // lane; capture-free forms reuse only the permanent cache's compiled RE2.
    bool literal_cache_requested = cache_static_literal;
    bool capture_free_literal = pattern_len >= 0 &&
        !memchr(pattern, '(', (size_t)pattern_len);
    if (cache_static_literal && pattern_len < 1024) cache_static_literal = false;
    uint64_t cache_key = cache_static_literal
        ? js_regex_cache_key(pattern, pattern_len, flags, flags_len) : 0;
    if (cache_static_literal) {
        auto cache_it = g_regex_compile_cache.find(cache_key);
        if (cache_it != g_regex_compile_cache.end()) {
            auto& ce = cache_it->second;
            bool same_source = ce.source_len == pattern_len && ce.source &&
                memcmp(ce.source, pattern, (size_t)pattern_len) == 0;
            bool same_flags = ce.canonical_flags_len == flags_len &&
                (!flags_len || (ce.canonical_flags &&
                    memcmp(ce.canonical_flags, flags, (size_t)flags_len) == 0));
            if (same_source && same_flags) {
                // The cached JsRegexData is immutable; each evaluation still
                // receives a fresh RegExp object with its own lastIndex.
                js_opt_trace_record(JS_OPT_REGEX_COMPILE_CACHE_HIT,
                    JS_OPT_REASON_NONE, JS_OPT_OUTCOME_TAKEN);
                return js_regex_build_object_from_cache(ce, false, flags, flags_len);
            }
        }
        js_opt_trace_record(JS_OPT_REGEX_COMPILE_CACHE_MISS,
            JS_OPT_REASON_NONE, JS_OPT_OUTCOME_FALLBACK);
    }
    char* literal_buf = NULL;
    int literal_len = 0;
    int special_property_kind = js_regex_detect_simple_property_repeat(pattern, pattern_len);
    if (special_property_kind == 0) {
        special_property_kind = js_regex_detect_simple_property_search(pattern,
            pattern_len);
    }
    if (special_property_kind == 0) {
        special_property_kind = js_regex_detect_property_repeat_loose(pattern, pattern_len);
    }
    if (special_property_kind == 0) {
        special_property_kind = js_regex_detect_regexpu_identifier_class(pattern, pattern_len);
    }
    if (special_property_kind != 0) {
        char canonical_flags[4];
        int canonical_flags_len = 0;
        bool has_indices = false;
        bool has_unicode = false;
        if (js_regex_parse_simple_fast_flags(flags, flags_len, canonical_flags,
                                             &canonical_flags_len, &has_indices, &has_unicode)) {
            JsRegexData* rd = (JsRegexData*)pool_calloc(js_input->pool, sizeof(JsRegexData));
            rd->special_property_kind = special_property_kind;
            rd->han_all_kind = js_regex_han_all_kind_from_pattern(pattern,
                pattern_len, flags, flags_len);
            rd->has_indices = has_indices;
            const char* stable_flags = js_regex_copy_stable_span(canonical_flags,
                canonical_flags_len);
            JsRegexCacheEntry ce = {rd, pattern, pattern_len, stable_flags,
                                    canonical_flags_len, false, has_indices, has_unicode, false};
            if (cache_static_literal) {
                rd->cache_owned = true;
                js_regex_cache_store(cache_key, ce);
            }
            return js_regex_build_object_from_cache(ce, !cache_static_literal, flags, flags_len);
        }
    }

    // Decode \u escapes inside named-group / \k<> identifier regions so escaped
    // names validate, compile, match, and key `groups` identically to literal
    // names. The original `pattern` is preserved below for `.source` and caching.
    std::string decoded_name_pat;
    const char* vpat = pattern;
    int vpat_len = pattern_len;
    StrBuf* normalized_names = NULL;
    if (!js_regexp_decode_name_escapes(pattern, pattern_len, &normalized_names)) return ItemError;
    if (normalized_names) {
        decoded_name_pat.assign(normalized_names->str, normalized_names->length);
        strbuf_free(normalized_names);
        vpat = decoded_name_pat.c_str();
        vpat_len = (int)decoded_name_pat.size();
    }

    JsRegExpCompileInfo compile_info;
    if (!js_regexp_compile_frontend(vpat, vpat_len, flags, flags_len, &compile_info)) {
        Item m = js_name_item(compile_info.error, strlen(compile_info.error));
        return js_throw_syntax_error(m);
    }

    // Reject named groups whose (decoded) identifier is not a valid ECMAScript
    // IdentifierName. RE2's unicode name validation is more permissive than JS.
    if (!js_regex_named_groups_valid(vpat, vpat_len)) {
        char errbuf[256];
        snprintf(errbuf, sizeof(errbuf),
            "Invalid regular expression: /%.*s/%.*s: invalid group specifier name",
            pattern_len, pattern, flags_len, flags);
        Item m = js_name_item(errbuf, strlen(errbuf));
        return js_throw_syntax_error(m);
    }

    // D8.2.6: standalone ECMAScript character classes carry an explicit
    // matcher representation instead of reaching through a physical RE2 lane.
    // This follows frontend validation so it shares the general RegExp syntax
    // and flag contract.
    {
        JsRegexData simple_class = {};
        if (js_regex_detect_simple_class(pattern, pattern_len,
                &compile_info, &simple_class.simple_class)) {
            JsRegexData* rd = (JsRegexData*)pool_calloc(js_input->pool,
                sizeof(JsRegexData));
            if (!rd) return ItemError;
            *rd = simple_class;
            rd->global = compile_info.global;
            rd->ignore_case = compile_info.ignore_case;
            rd->multiline = compile_info.multiline;
            rd->sticky = compile_info.sticky;
            rd->has_indices = compile_info.has_indices;
            rd->unicode = compile_info.unicode || compile_info.unicode_sets;
            const char* stable_flags = js_regex_copy_stable_span(
                compile_info.canonical_flags, compile_info.canonical_flags_len);
            JsRegexCacheEntry entry = {rd, pattern, pattern_len, stable_flags,
                compile_info.canonical_flags_len, compile_info.dot_all,
                compile_info.has_indices, rd->unicode, compile_info.unicode_sets};
            return js_regex_build_object_from_cache(entry, !cache_static_literal, flags, flags_len);
        }
    }

    if (flags_len == 0 &&
        js_regex_try_make_literal_fast(pattern, pattern_len, flags, flags_len,
                                       &literal_buf, &literal_len)) {
        JsRegexData* rd = (JsRegexData*)pool_calloc(js_input->pool, sizeof(JsRegexData));
        rd->literal_fast = true;
        rd->literal_pattern = literal_buf;
        rd->literal_pattern_len = literal_len;
        static const char empty_flags[] = "";
        JsRegexCacheEntry ce = {rd, pattern, pattern_len, empty_flags, 0, false, false, false, false};
        return js_regex_build_object_from_cache(ce, !cache_static_literal, flags, flags_len);
    }

    bool has_re2_name_alias = js_regex_pattern_has_re2_name_alias(pattern, pattern_len);
    bool has_unicode = compile_info.unicode || compile_info.unicode_sets;
    bool needs_utf16_subject = !has_unicode &&
        (js_regex_pattern_has_surrogate_unit(pattern, pattern_len) ||
         js_regex_pattern_has_dot_atom(pattern, pattern_len));

    // Check permanent RE2 cache — survives pool resets, avoids recompiling huge regex literals between tests
    // Direct RE2 reuse is safe for large generated property classes and for
    // capture-free scalar literals; capture-bearing short regexps can carry
    // JS-specific result normalization state and must retain fresh engines.
    bool capture_free_short_literal = pattern_len <= 8 && capture_free_literal;
    if (literal_cache_requested && !cache_static_literal &&
            !capture_free_short_literal) {
        js_opt_trace_record(JS_OPT_REGEX_FRESH_WRAPPER,
            JS_OPT_REASON_CAPTURE_BEARING_SHORT_REGEX, JS_OPT_OUTCOME_TAKEN);
    }
    // Capture-free literals can safely share the immutable RE2 program across
    // fresh JsRegexData wrappers of every size. Capture-bearing medium forms
    // retain their independent matcher state.
    bool permanent_cache_requested = literal_cache_requested &&
        (pattern_len >= 1024 || capture_free_literal);
    uint64_t perm_key = permanent_cache_requested
        ? js_regex_content_hash(pattern, pattern_len, flags, flags_len) : 0;
    if (permanent_cache_requested && special_property_kind == 0 &&
            !has_re2_name_alias && !needs_utf16_subject) {
        auto perm_it = g_re2_permanent_cache.find(perm_key);
        if (perm_it != g_re2_permanent_cache.end()) {
            auto& pe = perm_it->second;
            if (pe.source_len == pattern_len) {
                // reuse permanent RE2; create fresh JsRegexData (pool-allocated) for this test
                JsRegexData* rd = (JsRegexData*)pool_calloc(js_input->pool, sizeof(JsRegexData));
                rd->re2 = pe.re2;
                rd->re2_permanent_owned = true;
                rd->global = pe.global;
                rd->ignore_case = pe.ignore_case;
                rd->multiline = pe.multiline;
                rd->sticky = pe.sticky;
                rd->has_indices = pe.has_indices;
                rd->unicode = pe.has_unicode;
                JsRegexCacheEntry ce = {rd, pattern, pattern_len, pe.canonical_flags, pe.canonical_flags_len,
                                        pe.dot_all, pe.has_indices, pe.has_unicode, pe.has_unicode_sets};
                rd->cache_owned = true;
                // Short literals deliberately skip the compile-cache key so
                // each RegExp gets a fresh wrapper.  The permanent RE2 owner
                // must not route that keyless entry through compile-cache key
                // zero, whose replacement path releases an unrelated regex
                // (S#22.2.3.1).
                if (cache_static_literal) {
                    js_regex_cache_store(cache_key, ce);
                } else {
                    js_opt_trace_record(JS_OPT_REGEX_KEYLESS_REJECT,
                        JS_OPT_REASON_KEYLESS_CACHE_ENTRY, JS_OPT_OUTCOME_TAKEN);
                }
                js_opt_trace_record(JS_OPT_REGEX_PERMANENT_CACHE_HIT,
                    JS_OPT_REASON_NONE, JS_OPT_OUTCOME_TAKEN);
                return js_regex_build_object_from_cache(ce, false, flags, flags_len);
            }
        }
    }

    // If v flag is present, preprocess set subtraction [A--B] and intersection [A&&B]
    // by transforming them into RE2-compatible character classes.
    std::string v_processed;
    const char* effective_pattern = vpat;
    int effective_pattern_len = vpat_len;
    JsRegexNameAliasList named_aliases;
    // Unicode binary properties such as Alphabetic are valid in both /u and
    // /v but RE2 does not recognize all of their names. Flatten their generated
    // ranges together with /v set operations before RE2 sees the class.
    // The rewriter below only flattens property escapes that sit *inside* a
    // class, so a bare \p{White_Space} reached RE2 unflattened and threw
    // "invalid character class range", while the identical [\p{White_Space}]
    // matched fine. Wrap bare property escapes in a one-element class first so
    // both spellings take the same path. 13 of the 20 most common binary
    // properties were affected (White_Space, Alphabetic, Math, Uppercase, ...).
    std::string bare_property_wrapped;
    if (compile_info.unicode || compile_info.unicode_sets) {
        int class_depth = 0;
        bool wrapped_any = false;
        for (int i = 0; i < vpat_len; i++) {
            char c = vpat[i];
            if (c == '\\' && i + 1 < vpat_len) {
                char nx = vpat[i + 1];
                if (class_depth == 0 && (nx == 'p' || nx == 'P') &&
                        i + 2 < vpat_len && vpat[i + 2] == '{') {
                    int close = i + 3;
                    while (close < vpat_len && vpat[close] != '}') close++;
                    if (close < vpat_len) {
                        bare_property_wrapped += (nx == 'P') ? "[^\\p{" : "[\\p{";
                        bare_property_wrapped.append(vpat + i + 3, (size_t)(close - (i + 3)));
                        bare_property_wrapped += "}]";
                        i = close;
                        wrapped_any = true;
                        continue;
                    }
                }
                bare_property_wrapped += c;
                bare_property_wrapped += nx;
                i++;
                continue;
            }
            if (c == '[') class_depth++;
            else if (c == ']' && class_depth > 0) class_depth--;
            bare_property_wrapped += c;
        }
        if (wrapped_any) {
            vpat = bare_property_wrapped.c_str();
            vpat_len = (int)bare_property_wrapped.size();
        }
    }
    if (compile_info.unicode || compile_info.unicode_sets) {
        char* rewritten = nullptr;
        int rewritten_len = 0;
        if (js_regex_wrapper_rewrite_v_flag_classes_c(vpat, vpat_len, &rewritten, &rewritten_len)
            && rewritten) {
            v_processed.assign(rewritten, rewritten_len);
            mem_free(rewritten);
            effective_pattern = v_processed.c_str();
            effective_pattern_len = (int)v_processed.size();
        }
    }
    std::string named_backref_processed;
    {
        int rewritten_len = 0;
        char* rewritten = js_regexp_rewrite_named_backrefs(
            effective_pattern, effective_pattern_len, &rewritten_len);
        if (rewritten) {
            named_backref_processed.assign(rewritten, rewritten_len);
            mem_free(rewritten);
            effective_pattern = named_backref_processed.c_str();
            effective_pattern_len = (int)named_backref_processed.size();
        }
    }

    // Decide routing to the spec backtracking matcher early — before the RE2
    // preprocessing drops forward backreferences and rewrites named groups — so
    // those constructs survive into the pattern the backtracker compiles.
    // Assertions and backreferences have one semantic engine. Keeping a
    // second route for simple forms would duplicate capture and retry
    // behavior that the backtracker already implements.  The Unicode-sets
    // class rewriter runs before this decision, so both paths consume its
    // normalized character classes.
    JsRegexScannerAnalysis route_analysis = js_regex_scanner_analyze(
        effective_pattern, effective_pattern_len, compile_info.multiline);
    // A scanner failure must not certify the RE2 path for a pattern it could
    // not classify. An unsupported analysis (for example a quantifier bound
    // beyond the scanner's int range) is a required backtracker route
    // (JS_Regex.md §9.1); only a pattern that route cannot own is an error.
    if ((route_analysis.reasons & JS_REGEX_SCANNER_REASON_ALLOCATION_FAILURE) ||
            ((route_analysis.reasons & JS_REGEX_SCANNER_REASON_UNSUPPORTED) &&
             special_property_kind != 0)) {
        return js_throw_range_error("RegExp routing analysis cannot classify pattern");
    }
    bool route_to_bt = (special_property_kind == 0) &&
        route_analysis.reasons != JS_REGEX_SCANNER_REASON_NONE;

    // count capture groups for backreference validation (Annex B: \8/\9 identity escapes)
    int total_groups = 0;
    {
        int bd = 0;
        for (int i = 0; i < effective_pattern_len; i++) {
            if (effective_pattern[i] == '\\' && i + 1 < effective_pattern_len) { i++; continue; }
            if (effective_pattern[i] == '[') bd++;
            else if (effective_pattern[i] == ']' && bd > 0) bd--;
            else if (effective_pattern[i] == '(' && bd == 0 && i + 1 < effective_pattern_len) {
                if (effective_pattern[i + 1] != '?') total_groups++;
                else if (i + 3 < effective_pattern_len && effective_pattern[i + 2] == '<' &&
                         effective_pattern[i + 3] != '=' && effective_pattern[i + 3] != '!') total_groups++;
                else if (i + 4 < effective_pattern_len && effective_pattern[i + 2] == 'P' &&
                         effective_pattern[i + 3] == '<') total_groups++;
            }
        }
    }

    // Preprocess pattern: expand JS \s / \S to the full Unicode whitespace class,
    // since RE2's \s only matches ASCII whitespace but JS \s is Unicode-aware.
    // JS \s = [ \t\n\r\f\v\u00A0\u1680\u2000-\u200A\u2028\u2029\u202F\u205F\u3000\uFEFF]
    // RE2 equivalent: [\p{Z}\t\n\r\f\x0b\x{FEFF}]  (\p{Z} covers Zs+Zl+Zp categories)
    // We also need to expand \S (non-whitespace).
    static const char* S_EXPAND = "[\\p{Z}\\t\\n\\r\\f\\x0b\\x{FEFF}]";
    static const char* S_EXPAND_INNER = "\\p{Z}\\t\\n\\r\\f\\x0b\\x{FEFF}";  // inside existing []
    static const char* NOT_S_EXPAND = "[^\\p{Z}\\t\\n\\r\\f\\x0b\\x{FEFF}]";
    bool requested_dot_all = compile_info.dot_all;
    std::string processed_pattern;
    processed_pattern.reserve(effective_pattern_len + 64);
    int bracket_depth = 0;
    for (int i = 0; i < effective_pattern_len; i++) {
        if (effective_pattern[i] == '\\' && i + 1 < effective_pattern_len) {
            char next = effective_pattern[i + 1];
            if ((next == 'p' || next == 'P') && i + 2 < effective_pattern_len &&
                effective_pattern[i + 2] == '{') {
                int close = i + 3;
                while (close < effective_pattern_len && effective_pattern[close] != '}') close++;
                if (close < effective_pattern_len) {
                    bool negate_property = next == 'P';
                    std::string property_class;
                    if (js_regex_append_property_class_escape(property_class,
                            effective_pattern + i + 3, close - (i + 3),
                            negate_property, bracket_depth > 0)) {
                        processed_pattern += property_class;
                        i = close;
                        continue;
                    }
                }
            }
            // Inside a JS character class, \b is a backspace character, not a
            // word-boundary assertion. RE2 treats \b as an assertion, so make
            // the character semantics explicit before compiling.
            if (next == 'b' && bracket_depth > 0) {
                processed_pattern += "\\x{08}";
                i++;
                continue;
            }
            if (next == 's') {
                if (bracket_depth > 0) {
                    processed_pattern += S_EXPAND_INNER; // inline within existing []
                } else {
                    processed_pattern += S_EXPAND;
                }
                i++;
                continue;
            }
            if (next == 'S') {
                if (bracket_depth > 0) {
                    // can't negate inside existing class; keep as \S (best effort)
                    processed_pattern += "\\S";
                } else {
                    processed_pattern += NOT_S_EXPAND;
                }
                i++;
                continue;
            }
            bool legacy_non_unicode = !compile_info.unicode && !compile_info.unicode_sets;
            // Preserve backreferences for the spec backtracker to evaluate.
            // Direct RE2 is selected only after the routing scan rules them out.
            // Annex B: \N is an identity escape if N > total capture groups
            if (next == '0' && bracket_depth == 0 && legacy_non_unicode) {
                i = js_regex_append_legacy_octal_escape(processed_pattern,
                    effective_pattern, effective_pattern_len, i + 1);
                continue;
            }
            if (next >= '1' && next <= '9' && bracket_depth == 0) {
                int ref_num = next - '0';
                if (ref_num > total_groups) {
                    if (legacy_non_unicode && next <= '7') {
                        i = js_regex_append_legacy_octal_escape(processed_pattern,
                            effective_pattern, effective_pattern_len, i + 1);
                    } else {
                        // identity escape: treat \8/\9 as literal characters in legacy mode
                        processed_pattern += next;
                        i++;
                    }
                } else {
                    int groups_before_ref = js_regex_count_capture_groups_before(effective_pattern,
                        effective_pattern_len, i);
                    if (ref_num > groups_before_ref && !route_to_bt) {
                        // RE2 path: a forward backreference matches the empty string,
                        // so drop it. The backtracker keeps it and evaluates it per spec.
                        i++;
                        continue;
                    }
                    processed_pattern += '\\';
                    processed_pattern += next;
                    i++;
                }
                continue;
            }
            // ES spec §22.2.1.10 ControlEscape: \c followed by ASCII letter [A-Za-z]
            // yields the character with code point (letter & 0x1F).
            // RE2 doesn't support \c, so translate to \x{NN}.
            // Annex B §B.1.4: inside a non-unicode character class, \cN where
            // N is a decimal digit or '_' is also accepted (yields N & 0x1F).
            if (next == 'c') {
                char cl = (i + 2 < effective_pattern_len) ? effective_pattern[i + 2] : '\0';
                if (i + 2 < effective_pattern_len &&
                    ((cl >= 'A' && cl <= 'Z') || (cl >= 'a' && cl <= 'z'))) {
                    char buf[10];
                    int cp = cl & 0x1F;
                    snprintf(buf, sizeof(buf), "\\x{%X}", cp);
                    processed_pattern += buf;
                    i += 2; // consume \c and the letter (loop will i++)
                    continue;
                }
                if (legacy_non_unicode && bracket_depth > 0 && i + 2 < effective_pattern_len &&
                    ((cl >= '0' && cl <= '9') || cl == '_')) {
                    char buf[10];
                    int cp = cl & 0x1F;
                    snprintf(buf, sizeof(buf), "\\x{%X}", cp);
                    processed_pattern += buf;
                    i += 2; // consume \c and the class-control character
                    continue;
                }
                if (legacy_non_unicode) {
                    js_regex_append_literal_byte(processed_pattern, '\\', bracket_depth > 0);
                    js_regex_append_literal_byte(processed_pattern, 'c', bracket_depth > 0);
                    if (i + 2 < effective_pattern_len && !(bracket_depth > 0 && effective_pattern[i + 2] == ']')) {
                        i = js_regex_append_legacy_literal_escape(processed_pattern,
                            effective_pattern, effective_pattern_len, i + 2, bracket_depth > 0);
                    } else {
                        i++;
                    }
                    continue;
                }
            }
            // consume the 2-char escape sequence as-is
            // but convert JS \uXXXX to RE2 \x{XXXX}
            if (next == 'u') {
                // only Unicode mode treats the braced spelling as a character escape.
                if (!legacy_non_unicode && i + 2 < effective_pattern_len && effective_pattern[i + 2] == '{') {
                    int j = i + 3;
                    while (j < effective_pattern_len && effective_pattern[j] != '}') j++;
                    if (j < effective_pattern_len) {
                        processed_pattern += "\\x{";
                        processed_pattern.append(effective_pattern + i + 3, j - (i + 3));
                        processed_pattern += '}';
                        i = j;
                        continue;
                    }
                }
                // \uXXXX form (exactly 4 hex digits)
                if (i + 5 < effective_pattern_len) {
                    int value = 0;
                    bool all_hex = true;
                    for (int j = i + 2; j < i + 6; j++) {
                        int hv = str_hex_val(effective_pattern[j]);
                        if (hv < 0) {
                            all_hex = false; break;
                        }
                        value = (value << 4) | hv;
                    }
                    if (all_hex) {
                        bool unicode_mode = compile_info.unicode || compile_info.unicode_sets;
                        if (unicode_mode && utf_is_high_surrogate((uint32_t)value) &&
                            i + 11 < effective_pattern_len &&
                            effective_pattern[i + 6] == '\\' &&
                            effective_pattern[i + 7] == 'u') {
                            int low = 0;
                            bool low_hex = true;
                            for (int j = i + 8; j < i + 12; j++) {
                                int hv = str_hex_val(effective_pattern[j]);
                                if (hv < 0) { low_hex = false; break; }
                                low = (low << 4) | hv;
                            }
                            uint32_t cp = low_hex ? utf16_decode_pair((uint16_t)value, (uint16_t)low) : 0;
                            if (cp != 0) {
                                char buf[16];
                                snprintf(buf, sizeof(buf), "\\x{%X}", cp);
                                processed_pattern += buf;
                                i += 11;
                                continue;
                            }
                        }
                        processed_pattern += "\\x{";
                        processed_pattern.append(effective_pattern + i + 2, 4);
                        processed_pattern += '}';
                        i += 5; // skip \uXXXX (6 chars, loop will i++)
                        continue;
                    }
                }
                if (legacy_non_unicode) {
                    js_regex_append_literal_byte(processed_pattern, 'u', bracket_depth > 0);
                    i++;
                    continue;
                }
            }
            if (next == 'x') {
                bool complete_hex = false;
                if (i + 3 < effective_pattern_len) {
                    complete_hex = true;
                    for (int j = i + 2; j < i + 4; j++) {
                        char c = effective_pattern[j];
                        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                            complete_hex = false;
                            break;
                        }
                    }
                }
                if (legacy_non_unicode && !complete_hex) {
                    js_regex_append_literal_byte(processed_pattern, 'x', bracket_depth > 0);
                    i++;
                    continue;
                }
            }
            if (legacy_non_unicode && js_regex_is_legacy_identity_escape(next)) {
                i = js_regex_append_legacy_literal_escape(processed_pattern,
                    effective_pattern, effective_pattern_len, i + 1, bracket_depth > 0);
                continue;
            }
            processed_pattern += effective_pattern[i];
            processed_pattern += effective_pattern[i + 1];
            i++;
            continue;
        }
        // JS [^] is a negated empty class, which matches any code point.
        // RE2 rejects it as a malformed class, so lower it to an explicit Any.
        if (bracket_depth == 0 && effective_pattern[i] == '[' &&
            i + 2 < effective_pattern_len &&
            effective_pattern[i + 1] == '^' && effective_pattern[i + 2] == ']') {
            processed_pattern += "[\\x{00}-\\x{10FFFF}]";
            i += 2;
            continue;
        }
        // JS dot without /s excludes all line terminators: LF, CR, LS, and PS.
        // RE2's dot excludes only LF in the direct path, so spell out the class.
        if (bracket_depth == 0 && effective_pattern[i] == '.' && !requested_dot_all) {
            processed_pattern += "[^\\n\\r\\x{2028}\\x{2029}]";
            continue;
        }
        if (effective_pattern[i] == '[') {
            bracket_depth++;
        } else if (effective_pattern[i] == ']') {
            if (bracket_depth > 0) bracket_depth--;
        }
        if (bracket_depth > 0 && !compile_info.unicode && !compile_info.unicode_sets &&
            effective_pattern[i] == '-' && i + 3 < effective_pattern_len &&
            effective_pattern[i + 1] == '-' && effective_pattern[i + 2] == '\\') {
            char esc = effective_pattern[i + 3];
            if (js_regex_is_class_escape_shorthand(esc)) {
                processed_pattern += '-';
                i++;
                continue;
            }
        }
        if (bracket_depth > 0 && !compile_info.unicode && !compile_info.unicode_sets &&
            effective_pattern[i] == '-') {
            bool prev_is_shorthand = i >= 2 && effective_pattern[i - 2] == '\\' &&
                js_regex_is_class_escape_shorthand(effective_pattern[i - 1]);
            bool next_is_shorthand = i + 2 < effective_pattern_len && effective_pattern[i + 1] == '\\' &&
                js_regex_is_class_escape_shorthand(effective_pattern[i + 2]);
            if (prev_is_shorthand || next_is_shorthand) {
                processed_pattern += "\\-";
                continue;
            }
        }
        processed_pattern += effective_pattern[i];
    }

    // Post-process: fix patterns RE2 cannot handle
    // 1. Replace empty character class [] with a never-matching pattern
    {
        size_t pos = 0;
        while ((pos = processed_pattern.find("[]", pos)) != std::string::npos) {
            // check it's not preceded by backslash (escaped bracket)
            if (pos > 0 && processed_pattern[pos - 1] == '\\') { pos++; continue; }
            // check if [] is inside an existing character class — if so,
            // this [] is a literal `[` followed by the closing `]`, not an empty class
            {
                int bd = 0;
                for (size_t j = 0; j < pos; j++) {
                    if (processed_pattern[j] == '\\' && j + 1 < pos) { j++; continue; }
                    if (processed_pattern[j] == '[' && bd == 0) bd++;
                    else if (processed_pattern[j] == ']' && bd > 0) bd--;
                }
                if (bd > 0) { pos++; continue; }  // inside existing class — skip
            }
            // replace [] with \x{FFFE} (BOM internal — never in real text)
            processed_pattern.replace(pos, 2, "\\x{FFFE}");
            pos += 9;
        }
    }
    // 2. Lookahead assertions (?=...) and (?!...) are now handled by js_regex_wrapper
    //    instead of being stripped. The wrapper converts them to RE2-compatible patterns
    //    with post-match filters for correctness. Keep backreference \1-\9 → \w+ as
    //    fallback for patterns that don't go through the wrapper (legacy path).
    //    NOTE: The wrapper rewriting is done later at compile time, not here.
    // 3. Map unsupported Unicode property names to RE2-compatible equivalents
    {
        int canonical_len = 0;
        char* canonicalized = js_regexp_canonicalize_property_escapes(
            processed_pattern.c_str(), (int)processed_pattern.size(), &canonical_len);
        if (canonicalized) {
            processed_pattern.assign(canonicalized, canonical_len);
            mem_free(canonicalized);
        }

        // Short alias expansion: \p{Ideo} → \p{Ideographic}, etc.
        // ES2018 specifies both canonical names and short aliases for property escapes.
        static const struct { const char* alias; int alias_len; const char* canonical; int canonical_len; } prop_aliases[] = {
            {"\\p{Ideo}",  8, "\\p{Ideographic}", 16},
            {"\\P{Ideo}",  8, "\\P{Ideographic}", 16},
        };
        for (int pa = 0; pa < (int)(sizeof(prop_aliases)/sizeof(prop_aliases[0])); pa++) {
            size_t pos = 0;
            while ((pos = processed_pattern.find(prop_aliases[pa].alias, pos)) != std::string::npos) {
                processed_pattern.replace(pos, prop_aliases[pa].alias_len, prop_aliases[pa].canonical);
                pos += prop_aliases[pa].canonical_len;
            }
        }
        // \p{Ideographic} → \p{Han} (covers CJK Unified Ideographs)
        size_t pos = 0;
        while ((pos = processed_pattern.find("\\p{Ideographic}", pos)) != std::string::npos) {
            processed_pattern.replace(pos, 15, "\\p{Han}");
            pos += 7;
        }
        // \P{Ideographic} → \P{Han}
        pos = 0;
        while ((pos = processed_pattern.find("\\P{Ideographic}", pos)) != std::string::npos) {
            processed_pattern.replace(pos, 15, "\\P{Han}");
            pos += 7;
        }
        // \p{XID_Start} → [\p{L}\p{Nl}_] (Unicode identifier start chars)
        static const struct { const char* from; const char* to; } unicode_expansions[] = {
            {"\\p{XID_Start}",     "[\\p{L}\\p{Nl}_]"},
            {"\\P{XID_Start}",     "[^\\p{L}\\p{Nl}_]"},
            {"\\p{XID_Continue}",  "[\\p{L}\\p{Nl}\\p{Nd}\\p{Mn}\\p{Mc}\\p{Pc}_]"},
            {"\\P{XID_Continue}",  "[^\\p{L}\\p{Nl}\\p{Nd}\\p{Mn}\\p{Mc}\\p{Pc}_]"},
            {"\\p{ID_Start}",      "[\\p{L}\\p{Nl}_]"},
            {"\\P{ID_Start}",      "[^\\p{L}\\p{Nl}_]"},
            {"\\p{ID_Continue}",   "[\\p{L}\\p{Nl}\\p{Nd}\\p{Mn}\\p{Mc}\\p{Pc}_]"},
            {"\\P{ID_Continue}",   "[^\\p{L}\\p{Nl}\\p{Nd}\\p{Mn}\\p{Mc}\\p{Pc}_]"},
            {"\\p{ASCII}",         "[\\x{00}-\\x{7F}]"},
            {"\\P{ASCII}",         "[^\\x{00}-\\x{7F}]"},
            {"\\p{Any}",           "[\\x{00}-\\x{10FFFF}]"},
            {"\\P{Any}",           "[^\\x{00}-\\x{10FFFF}]"},
            {"\\p{LC}",            "[\\p{Lu}\\p{Ll}\\p{Lt}]"},
            {"\\P{LC}",            "[^\\p{Lu}\\p{Ll}\\p{Lt}]"},
            {"\\p{L&}",            "[\\p{Lu}\\p{Ll}\\p{Lt}]"},
            {"\\P{L&}",            "[^\\p{Lu}\\p{Ll}\\p{Lt}]"},
            // Emoji-related Unicode properties (approximate ranges for RE2 compatibility)
            {"\\p{Regional_Indicator}", "[\\x{1F1E6}-\\x{1F1FF}]"},
            {"\\P{Regional_Indicator}", "[^\\x{1F1E6}-\\x{1F1FF}]"},
            {"\\p{Emoji_Presentation}", "[\\x{231A}\\x{231B}\\x{23E9}-\\x{23F3}\\x{23F8}-\\x{23FA}\\x{25FD}\\x{25FE}\\x{2614}\\x{2615}\\x{2648}-\\x{2653}\\x{267F}\\x{2693}\\x{26A1}\\x{26AA}\\x{26AB}\\x{26BD}\\x{26BE}\\x{26C4}\\x{26C5}\\x{26CE}\\x{26D4}\\x{26EA}\\x{26F2}\\x{26F3}\\x{26F5}\\x{26FA}\\x{26FD}\\x{2702}\\x{2705}\\x{2708}-\\x{270D}\\x{270F}\\x{2712}\\x{2714}\\x{2716}\\x{271D}\\x{2721}\\x{2728}\\x{2733}\\x{2734}\\x{2744}\\x{2747}\\x{274C}\\x{274E}\\x{2753}-\\x{2755}\\x{2757}\\x{2763}\\x{2764}\\x{2795}-\\x{2797}\\x{27A1}\\x{27B0}\\x{27BF}\\x{2934}\\x{2935}\\x{2B05}-\\x{2B07}\\x{2B1B}\\x{2B1C}\\x{2B50}\\x{2B55}\\x{3030}\\x{303D}\\x{3297}\\x{3299}\\x{1F004}\\x{1F0CF}\\x{1F170}\\x{1F171}\\x{1F17E}\\x{1F17F}\\x{1F18E}\\x{1F191}-\\x{1F19A}\\x{1F1E0}-\\x{1F1FF}\\x{1F201}\\x{1F202}\\x{1F21A}\\x{1F22F}\\x{1F232}-\\x{1F23A}\\x{1F250}\\x{1F251}\\x{1F300}-\\x{1F321}\\x{1F324}-\\x{1F393}\\x{1F396}\\x{1F397}\\x{1F399}-\\x{1F39B}\\x{1F39E}-\\x{1F3F0}\\x{1F3F3}-\\x{1F3F5}\\x{1F3F7}-\\x{1F4FD}\\x{1F4FF}-\\x{1F53D}\\x{1F549}-\\x{1F54E}\\x{1F550}-\\x{1F567}\\x{1F56F}\\x{1F570}\\x{1F573}-\\x{1F57A}\\x{1F587}\\x{1F58A}-\\x{1F58D}\\x{1F590}\\x{1F595}\\x{1F596}\\x{1F5A4}\\x{1F5A5}\\x{1F5A8}\\x{1F5B1}\\x{1F5B2}\\x{1F5BC}\\x{1F5C2}-\\x{1F5C4}\\x{1F5D1}-\\x{1F5D3}\\x{1F5DC}-\\x{1F5DE}\\x{1F5E1}\\x{1F5E3}\\x{1F5E8}\\x{1F5EF}\\x{1F5F3}\\x{1F5FA}-\\x{1F64F}\\x{1F680}-\\x{1F6C5}\\x{1F6CB}-\\x{1F6D2}\\x{1F6D5}-\\x{1F6D7}\\x{1F6E0}-\\x{1F6E5}\\x{1F6E9}\\x{1F6EB}\\x{1F6EC}\\x{1F6F0}\\x{1F6F3}-\\x{1F6FC}\\x{1F7E0}-\\x{1F7EB}\\x{1F90C}-\\x{1F93A}\\x{1F93C}-\\x{1F945}\\x{1F947}-\\x{1F978}\\x{1F97A}-\\x{1F9CB}\\x{1F9CD}-\\x{1F9FF}\\x{1FA70}-\\x{1FA74}\\x{1FA78}-\\x{1FA7A}\\x{1FA80}-\\x{1FA86}\\x{1FA90}-\\x{1FAA8}\\x{1FAB0}-\\x{1FAB6}\\x{1FAC0}-\\x{1FAC2}\\x{1FAD0}-\\x{1FAD6}]"},
            {"\\P{Emoji_Presentation}", "[^\\x{231A}\\x{231B}\\x{23E9}-\\x{23F3}\\x{23F8}-\\x{23FA}\\x{25FD}\\x{25FE}\\x{2614}\\x{2615}\\x{2648}-\\x{2653}\\x{267F}\\x{2693}\\x{26A1}\\x{26AA}\\x{26AB}\\x{26BD}\\x{26BE}\\x{26C4}\\x{26C5}\\x{26CE}\\x{26D4}\\x{26EA}\\x{26F2}\\x{26F3}\\x{26F5}\\x{26FA}\\x{26FD}\\x{2702}\\x{2705}\\x{2708}-\\x{270D}\\x{270F}\\x{2712}\\x{2714}\\x{2716}\\x{271D}\\x{2721}\\x{2728}\\x{2733}\\x{2734}\\x{2744}\\x{2747}\\x{274C}\\x{274E}\\x{2753}-\\x{2755}\\x{2757}\\x{2763}\\x{2764}\\x{2795}-\\x{2797}\\x{27A1}\\x{27B0}\\x{27BF}\\x{2934}\\x{2935}\\x{2B05}-\\x{2B07}\\x{2B1B}\\x{2B1C}\\x{2B50}\\x{2B55}\\x{3030}\\x{303D}\\x{3297}\\x{3299}\\x{1F004}\\x{1F0CF}\\x{1F170}\\x{1F171}\\x{1F17E}\\x{1F17F}\\x{1F18E}\\x{1F191}-\\x{1F19A}\\x{1F1E0}-\\x{1F1FF}\\x{1F201}\\x{1F202}\\x{1F21A}\\x{1F22F}\\x{1F232}-\\x{1F23A}\\x{1F250}\\x{1F251}\\x{1F300}-\\x{1F321}\\x{1F324}-\\x{1F393}\\x{1F396}\\x{1F397}\\x{1F399}-\\x{1F39B}\\x{1F39E}-\\x{1F3F0}\\x{1F3F3}-\\x{1F3F5}\\x{1F3F7}-\\x{1F4FD}\\x{1F4FF}-\\x{1F53D}\\x{1F549}-\\x{1F54E}\\x{1F550}-\\x{1F567}\\x{1F56F}\\x{1F570}\\x{1F573}-\\x{1F57A}\\x{1F587}\\x{1F58A}-\\x{1F58D}\\x{1F590}\\x{1F595}\\x{1F596}\\x{1F5A4}\\x{1F5A5}\\x{1F5A8}\\x{1F5B1}\\x{1F5B2}\\x{1F5BC}\\x{1F5C2}-\\x{1F5C4}\\x{1F5D1}-\\x{1F5D3}\\x{1F5DC}-\\x{1F5DE}\\x{1F5E1}\\x{1F5E3}\\x{1F5E8}\\x{1F5EF}\\x{1F5F3}\\x{1F5FA}-\\x{1F64F}\\x{1F680}-\\x{1F6C5}\\x{1F6CB}-\\x{1F6D2}\\x{1F6D5}-\\x{1F6D7}\\x{1F6E0}-\\x{1F6E5}\\x{1F6E9}\\x{1F6EB}\\x{1F6EC}\\x{1F6F0}\\x{1F6F3}-\\x{1F6FC}\\x{1F7E0}-\\x{1F7EB}\\x{1F90C}-\\x{1F93A}\\x{1F93C}-\\x{1F945}\\x{1F947}-\\x{1F978}\\x{1F97A}-\\x{1F9CB}\\x{1F9CD}-\\x{1F9FF}\\x{1FA70}-\\x{1FA74}\\x{1FA78}-\\x{1FA7A}\\x{1FA80}-\\x{1FA86}\\x{1FA90}-\\x{1FAA8}\\x{1FAB0}-\\x{1FAB6}\\x{1FAC0}-\\x{1FAC2}\\x{1FAD0}-\\x{1FAD6}]"},
            // Extended_Pictographic: simplified — covers Miscellaneous Symbols, Dingbats, Emoticons, Transport, Supplemental
            {"\\p{Extended_Pictographic}", "[\\x{00A9}\\x{00AE}\\x{203C}\\x{2049}\\x{2122}\\x{2139}\\x{2194}-\\x{2199}\\x{21A9}\\x{21AA}\\x{2328}\\x{23CF}\\x{23ED}-\\x{23EF}\\x{23F1}\\x{23F2}\\x{24C2}\\x{25AA}\\x{25AB}\\x{25B6}\\x{25C0}\\x{25FB}\\x{25FC}\\x{2600}-\\x{2604}\\x{260E}\\x{2611}\\x{2618}\\x{261D}\\x{2620}\\x{2622}\\x{2623}\\x{2626}\\x{262A}\\x{262E}\\x{262F}\\x{2638}-\\x{263A}\\x{2640}\\x{2642}\\x{265F}\\x{2660}\\x{2663}\\x{2665}\\x{2666}\\x{2668}\\x{267B}\\x{267E}\\x{2692}\\x{2694}-\\x{2697}\\x{2699}\\x{269B}\\x{269C}\\x{26A0}\\x{26A7}\\x{26B0}\\x{26B1}\\x{26C8}\\x{26CF}\\x{26D1}\\x{26D3}\\x{26E9}\\x{26F0}\\x{26F1}\\x{26F4}\\x{26F7}-\\x{26F9}\\x{2702}\\x{2708}\\x{2709}\\x{270C}\\x{270D}\\x{270F}\\x{2712}\\x{2714}\\x{2716}\\x{271D}\\x{2721}\\x{2733}\\x{2734}\\x{2744}\\x{2747}\\x{2763}\\x{2764}\\x{27A1}\\x{2934}\\x{2935}\\x{2B05}-\\x{2B07}\\x{1F000}-\\x{1F0FF}\\x{1F100}-\\x{1F1FF}\\x{1F200}-\\x{1F2FF}\\x{1F300}-\\x{1F9FF}\\x{1FA00}-\\x{1FA6F}\\x{1FA70}-\\x{1FAFF}]"},
            {"\\P{Extended_Pictographic}", "[^\\x{00A9}\\x{00AE}\\x{203C}\\x{2049}\\x{2122}\\x{2139}\\x{2194}-\\x{2199}\\x{21A9}\\x{21AA}\\x{2328}\\x{23CF}\\x{23ED}-\\x{23EF}\\x{23F1}\\x{23F2}\\x{24C2}\\x{25AA}\\x{25AB}\\x{25B6}\\x{25C0}\\x{25FB}\\x{25FC}\\x{2600}-\\x{2604}\\x{260E}\\x{2611}\\x{2618}\\x{261D}\\x{2620}\\x{2622}\\x{2623}\\x{2626}\\x{262A}\\x{262E}\\x{262F}\\x{2638}-\\x{263A}\\x{2640}\\x{2642}\\x{265F}\\x{2660}\\x{2663}\\x{2665}\\x{2666}\\x{2668}\\x{267B}\\x{267E}\\x{2692}\\x{2694}-\\x{2697}\\x{2699}\\x{269B}\\x{269C}\\x{26A0}\\x{26A7}\\x{26B0}\\x{26B1}\\x{26C8}\\x{26CF}\\x{26D1}\\x{26D3}\\x{26E9}\\x{26F0}\\x{26F1}\\x{26F4}\\x{26F7}-\\x{26F9}\\x{2702}\\x{2708}\\x{2709}\\x{270C}\\x{270D}\\x{270F}\\x{2712}\\x{2714}\\x{2716}\\x{271D}\\x{2721}\\x{2733}\\x{2734}\\x{2744}\\x{2747}\\x{2763}\\x{2764}\\x{27A1}\\x{2934}\\x{2935}\\x{2B05}-\\x{2B07}\\x{1F000}-\\x{1F0FF}\\x{1F100}-\\x{1F1FF}\\x{1F200}-\\x{1F2FF}\\x{1F300}-\\x{1F9FF}\\x{1FA00}-\\x{1FA6F}\\x{1FA70}-\\x{1FAFF}]"},
        };
        for (int ue = 0; ue < (int)(sizeof(unicode_expansions)/sizeof(unicode_expansions[0])); ue++) {
            int from_len = (int)strlen(unicode_expansions[ue].from);
            int to_len = (int)strlen(unicode_expansions[ue].to);
            size_t upos = 0;
            while ((upos = processed_pattern.find(unicode_expansions[ue].from, upos)) != std::string::npos) {
                processed_pattern.replace(upos, from_len, unicode_expansions[ue].to);
                upos += to_len;
            }
        }
        // \p{Script=X} → \p{X} and \p{General_Category=X} → \p{X}
        // RE2 uses short form directly: \p{Latin}, \p{L}, etc.
        for (const char* prefix : {"Script_Extensions=", "scx=", "Script=", "General_Category=", "gc=", "sc="}) {
            int prefix_len = (int)strlen(prefix);
            for (const char* pp : {"\\p{", "\\P{"}) {
                size_t upos = 0;
                while ((upos = processed_pattern.find(pp, upos)) != std::string::npos) {
                    size_t inner = upos + 3; // after \p{ or \P{
                    if (processed_pattern.compare(inner, prefix_len, prefix) == 0) {
                        // remove the prefix: \p{Script=Latin} → \p{Latin}
                        processed_pattern.erase(inner, prefix_len);
                    } else {
                        upos++;
                    }
                }
            }
        }
        if (special_property_kind == 0) {
            special_property_kind = js_regex_detect_simple_property_repeat(
                processed_pattern.c_str(), (int)processed_pattern.size());
        }
        if (special_property_kind == 0) {
            special_property_kind = js_regex_detect_simple_property_search(
                processed_pattern.c_str(), (int)processed_pattern.size());
        }
        // After prefix-strip, re-apply Unknown/Zzzz expansion (e.g.,
        // \p{Script_Extensions=Unknown} -> \p{Unknown}). RE2 has no native
        // category for unassigned/Unknown script, so build the ranges from
        // utf8proc's Unicode general-category table.
        if (special_property_kind == 0) {
            const std::string other_class = js_regex_unicode_category_class(false, false);
            const std::string not_other_class = js_regex_unicode_category_class(false, true);
            const std::string unassigned_class = js_regex_unicode_category_class(true, false);
            const std::string not_unassigned_class = js_regex_unicode_category_class(true, true);
            js_regex_replace_all(processed_pattern, "\\p{Other}", other_class);
            js_regex_replace_all(processed_pattern, "\\P{Other}", not_other_class);
            js_regex_replace_all(processed_pattern, "\\p{C}", other_class);
            js_regex_replace_all(processed_pattern, "\\P{C}", not_other_class);
            js_regex_replace_all(processed_pattern, "\\p{Unassigned}", unassigned_class);
            js_regex_replace_all(processed_pattern, "\\P{Unassigned}", not_unassigned_class);
            js_regex_replace_all(processed_pattern, "\\p{Cn}", unassigned_class);
            js_regex_replace_all(processed_pattern, "\\P{Cn}", not_unassigned_class);
            js_regex_replace_all(processed_pattern, "\\p{Unknown}", unassigned_class);
            js_regex_replace_all(processed_pattern, "\\P{Unknown}", not_unassigned_class);
            js_regex_replace_all(processed_pattern, "\\p{Zzzz}", unassigned_class);
            js_regex_replace_all(processed_pattern, "\\P{Zzzz}", not_unassigned_class);
        }
        static const struct { const char* from; const char* to; } unknown_expansions[] = {
            {"\\p{Hani}",    "\\p{Han}"},
            {"\\P{Hani}",    "\\P{Han}"},
        };
        for (int ue = 0; ue < (int)(sizeof(unknown_expansions)/sizeof(unknown_expansions[0])); ue++) {
            int from_len = (int)strlen(unknown_expansions[ue].from);
            int to_len = (int)strlen(unknown_expansions[ue].to);
            size_t upos = 0;
            while ((upos = processed_pattern.find(unknown_expansions[ue].from, upos)) != std::string::npos) {
                processed_pattern.replace(upos, from_len, unknown_expansions[ue].to);
                upos += to_len;
            }
        }
    }
    // 3c. Route hard backtracking-only patterns (backreferences, capturing /
    //     variable-length lookbehind, nested lookaround) to the spec backtracker.
    //     It consumes the normalized pattern here — before the RE2 named-group
    //     rewrite and (?m) prefix — and parses (?<name>...) natively.
    JsBtRegex* bt = nullptr;
    JsBtFlags btflags;
    btflags.ignore_case = compile_info.ignore_case;
    btflags.multiline = compile_info.multiline;
    btflags.dot_all = compile_info.dot_all;
    btflags.unicode = has_unicode;
    btflags.sticky = compile_info.sticky;
    if (route_to_bt) {
        // `processed_pattern` contains RE2-only rewrites such as expanding
        // `\s` through `\p{Z}`. Keep the backtracker on the normalized
        // ECMAScript pattern, whose parser owns those syntax forms directly.
        bt = js_bt_compile(effective_pattern, effective_pattern_len,
            btflags, js_input->pool);
        if (!bt) {
            // A required backtracking pattern cannot fall through to RE2, which changes its captures.
            log_debug("js regex router: backtracker failed to compile a required pattern");
            return js_throw_range_error("RegExp backtracking matcher cannot compile required pattern");
        }
    }
    // 3b. Lookbehind and all other assertions compile through the backtracker.
    //     The direct-RE2 conversion below runs only for patterns it does not own.
    //     Keeping this boundary explicit prevents RE2 preprocessing from changing
    //     a backtracking pattern's capture or assertion semantics.
    // 4. Convert JS named capture groups (?<name>...) to RE2 syntax (?P<name>...)
    //    Must NOT convert lookbehind (?<=...) or (?<!...)
    if (!bt) {
        size_t pos = 0;
        while ((pos = processed_pattern.find("(?<", pos)) != std::string::npos) {
            // skip escaped parens
            if (pos > 0 && processed_pattern[pos - 1] == '\\') { pos++; continue; }
            // check next char after (?< — if '=' or '!' it's lookbehind, skip
            size_t after = pos + 3;
            if (after < processed_pattern.size() &&
                (processed_pattern[after] == '=' || processed_pattern[after] == '!')) {
                pos++;
                continue;
            }
            // it's a named group (?<name>...) — insert 'P' to make (?P<name>...)
            // RE2 group names are narrower than ECMAScript IdentifierName. When JS
            // permits a name such as "$<astral>", compile under a safe alias and map it
            // back while building the public `groups` object.
            size_t name_end = processed_pattern.find(">", after);
            if (name_end == std::string::npos) {
                pos++;
                continue;
            }
            int name_len = (int)(name_end - after);
            if (js_regex_re2_group_name_needs_alias(
                    processed_pattern.c_str() + after, name_len)) {
                char alias_buf[32];
                int alias_len = snprintf(alias_buf, sizeof(alias_buf), "JsCap%d",
                    named_aliases.count() + 1);
                char* re2_copy = pool_dup_n(js_input->pool, alias_buf, alias_len);
                char* js_copy = pool_dup_n(js_input->pool,
                    processed_pattern.c_str() + after, name_len);
                if (!re2_copy || !js_copy) {
                    return js_throw_range_error("Cannot retain RegExp capture-name alias");
                }
                if (!named_aliases.append(re2_copy, alias_len, js_copy, name_len)) {
                    return js_throw_range_error("Cannot retain RegExp capture-name alias");
                }
                processed_pattern.replace(after, name_len, alias_buf, alias_len);
                processed_pattern.insert(pos + 2, "P");
                pos = pos + 4 + alias_len + 1;
            } else {
                processed_pattern.insert(pos + 2, "P");
                pos += 4; // skip past (?P<
            }
        }
    }

    // Bridge the RE2/Canonicalize case-folding gap (underfolded simple-fold pairs
    // for `iu`; the U+017F/U+212A over-fold for non-unicode `i`). No-op unless the
    // pattern actually contains the affected characters.
    js_regex_apply_casefold_fixups(processed_pattern, has_unicode, compile_info.ignore_case);

    // build RE2 options from flags
    re2::RE2::Options opts;
    opts.set_log_errors(false);
    opts.set_one_line(true);  // v18: JS default is non-multiline (^ and $ match string boundaries only)
    bool global = compile_info.global;
    bool multiline = compile_info.multiline;
    bool sticky = compile_info.sticky;
    if (compile_info.ignore_case) opts.set_case_sensitive(false);
    if (compile_info.multiline) opts.set_one_line(false);
    if (compile_info.dot_all) opts.set_dot_nl(true);
    // RE2: set_one_line(false) doesn't reliably enable multiline ^ and $,
    // so prepend (?m) inline flag when multiline mode is requested
    if (multiline) {
        processed_pattern = "(?m)" + processed_pattern;
    }
    literal_buf = NULL;
    literal_len = 0;
    bool literal_fast = js_regex_try_make_literal_fast(pattern, pattern_len, flags, flags_len,
                                                       &literal_buf, &literal_len);

    // Assertions and backreferences always compile through the backtracker.
    re2::RE2* re2 = nullptr;
    if (!bt && !literal_fast && special_property_kind == 0) {
        re2 = new re2::RE2(processed_pattern, opts);
        if (!re2->ok()) {
            bool size_limit = re2->error_code() == re2::RE2::ErrorPatternTooLarge;
            bool repeat_limit = re2->error_code() == re2::RE2::ErrorRepeatSize;
            delete re2;
            re2 = nullptr;
            if (size_limit || repeat_limit) {
                // Unicode classes with bounded repetition can exceed RE2's
                // program budget or nested-count limit; neither invalidates JS syntax.
                bt = js_bt_compile(effective_pattern, effective_pattern_len, btflags, js_input->pool);
                if (!bt && size_limit) return js_throw_range_error("RegExp matcher cannot compile size-limited pattern");
            }
            if (!bt) {
                // malformed bounds still take the ordinary SyntaxError path.
                re2 = new re2::RE2(re2::StringPiece(pattern, pattern_len), opts);
                if (!re2->ok()) {
                    log_error("js regex compile error: /%.*s/%.*s: %s",
                        pattern_len, pattern, flags_len, flags, re2->error().c_str());
                    char msg[512];
                    snprintf(msg, sizeof(msg), "Invalid regular expression: /%.*s/%.*s: %s",
                        pattern_len, pattern, flags_len, flags, re2->error().c_str());
                    delete re2;
                    Item m = js_name_item(msg, strlen(msg));
                    return js_throw_syntax_error(m);
                }
            }
        }
    }
    // store regex data in a pool-allocated struct
    JsRegexData* rd = (JsRegexData*)pool_calloc(js_input->pool, sizeof(JsRegexData));
    rd->re2 = re2;
    rd->bt = bt;
    rd->global = global;
    rd->ignore_case = !opts.case_sensitive();
    rd->multiline = multiline;
    rd->sticky = sticky;
    rd->has_indices = compile_info.has_indices;
    rd->unicode = has_unicode;
    rd->needs_utf16_subject = needs_utf16_subject;
    rd->literal_fast = literal_fast;
    rd->special_property_kind = special_property_kind;
    rd->han_all_kind = js_regex_han_all_kind_from_pattern(pattern, pattern_len,
        flags, flags_len);
    if (named_aliases.count() > 0) {
        rd->named_aliases = (JsRegexNameAlias*)pool_calloc(js_input->pool,
            sizeof(JsRegexNameAlias) * (size_t)named_aliases.count());
        if (!rd->named_aliases) {
            return js_throw_range_error("Cannot retain RegExp capture-name aliases");
        }
        rd->named_alias_count = named_aliases.count();
        for (int ai = 0; ai < rd->named_alias_count; ai++) {
            const JsRegexNameAlias* alias = named_aliases.at(ai);
            rd->named_aliases[ai] = *alias;
        }
    }
    if (literal_fast) {
        rd->literal_pattern = literal_buf;
        rd->literal_pattern_len = literal_len;
    }
    char canonical_flags[sizeof(compile_info.canonical_flags)];
    // v89: store flags in canonical order dgimsuy (ES spec §22.2.5.4)
    {
        str_copy(canonical_flags, sizeof(canonical_flags), compile_info.canonical_flags,
            compile_info.canonical_flags_len);
        flags_len = compile_info.canonical_flags_len;
    }
    bool dot_all = opts.dot_nl();
    RootFrame regex_roots(1);
    Rooted<Item> regex_obj_root(regex_roots,
        js_regex_build_object(rd, true, pattern, pattern_len, canonical_flags,
            flags_len, dot_all, compile_info.unicode_sets, flags, flags_len));
    // Store direct RE2 matchers in the permanent cache across batch resets.
    if (permanent_cache_requested && !bt && special_property_kind == 0 && !literal_fast && named_aliases.count() == 0 &&
        !needs_utf16_subject) {
        re2::RE2* perm_re2 = re2;
        char* perm_flags = new char[flags_len + 1];
        memcpy(perm_flags, canonical_flags, flags_len + 1);
        g_re2_permanent_cache[perm_key] = {perm_re2, global, !opts.case_sensitive(), multiline, sticky,
                                            dot_all, has_unicode, compile_info.unicode_sets,
                                            compile_info.has_indices, perm_flags,
                                            (int)strlen(perm_flags), pattern_len};
        rd->re2_permanent_owned = true;
    }
    // Store in regex compilation cache for future reuse
    if (cache_static_literal && special_property_kind == 0) {
        // Dynamic patterns commonly originate in short-lived eval strings.  Caching
        // their raw pointers retained every RegExp in the worker and could later
        // alias a recycled string address; only AST-owned literal spellings persist.
        char* cached_flags = (char*)pool_calloc(js_input->pool, flags_len + 1);
        memcpy(cached_flags, canonical_flags, flags_len + 1);
        rd->cache_owned = true;
        if (cache_static_literal) {
            js_regex_cache_store(cache_key, {rd, pattern, pattern_len, cached_flags,
                                                 (int)strlen(cached_flags), dot_all, compile_info.has_indices,
                                                 has_unicode, compile_info.unicode_sets});
        }
    }
    return regex_obj_root.get();
}

static const char* js_regex_copy_stable_span(const char* text, int length) {
    if (!text || length <= 0) return "";
    // Regex compilation performs GC allocations before it finishes reading the
    // span; copy moving JS strings into the input pool at this ABI boundary.
    char* copy = (char*)pool_calloc(js_input->pool, (size_t)length + 1);
    memcpy(copy, text, (size_t)length);
    return copy;
}

JS_FORWARD_ITEM(js_create_regex,
    (const char* pattern, int pattern_len, const char* flags, int flags_len),
    js_create_regex_impl,
    (js_regex_copy_stable_span(pattern, pattern_len), pattern_len,
        js_regex_copy_stable_span(flags, flags_len), flags_len, false))





// Create a RegExp from a source literal string like "/pattern/flags".
// Used by eval() fast path to bypass JIT for regexp literals.
extern "C" Item js_create_regexp_from_source(const char* src, size_t len) {
    if (len < 2 || src[0] != '/') return ItemNull;
    // Find the closing '/' (skip escaped chars and character classes)
    size_t i = 1;
    bool in_class = false;
    while (i < len) {
        unsigned char c = (unsigned char)src[i];
        if (c == 0x0A || c == 0x0D ||
            (i + 2 < len && c == 0xE2 &&
             (unsigned char)src[i + 1] == 0x80 &&
             ((unsigned char)src[i + 2] == 0xA8 || (unsigned char)src[i + 2] == 0xA9))) {
            const char* msg = "Invalid regular expression: line terminator in pattern";
            Item m = js_name_item(msg, (int)strlen(msg));
            return js_throw_syntax_error(m);
        }
        if (c == '\\' && i + 1 < len) {
            unsigned char n0 = (unsigned char)src[i + 1];
            if (n0 == 0x0A || n0 == 0x0D ||
                (i + 3 < len && n0 == 0xE2 &&
                 (unsigned char)src[i + 2] == 0x80 &&
                 ((unsigned char)src[i + 3] == 0xA8 || (unsigned char)src[i + 3] == 0xA9))) {
                Item m = js_name_item("Invalid regular expression: line terminator in escape");
                return js_throw_syntax_error(m);
            }
            i += 2;
            continue;
        }
        if (c == '[') { in_class = true; i++; continue; }
        if (c == ']' && in_class) { in_class = false; i++; continue; }
        if (c == '/' && !in_class) break;
        i++;
    }
    if (i >= len) return ItemNull;  // no closing '/'
    const char* pattern = src + 1;
    int pattern_len = (int)(i - 1);
    const char* flags = src + i + 1;
    int flags_len = (int)(len - i - 1);
    return js_create_regex(pattern, pattern_len, flags, flags_len);
}

// internal construction keeps the same constructor policy as the public native function.
extern "C" Item js_regexp_construct(Item pattern, Item flags) {
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    uint64_t pattern_home = 0, flags_home = 0;
    Rooted<Item> pattern_root(roots, lambda_item_adopt_scalar_home(pattern, &pattern_home));
    Rooted<Item> flags_root(roots, lambda_item_adopt_scalar_home(flags, &flags_home));
    Rooted<Item> constructor(roots, js_get_constructor(js_name_item("RegExp", 6)));
    if (item_is_error(constructor.get())) return constructor.get();
    return js_regexp_construct_with_ops(pattern_root.get(), flags_root.get(),
        constructor.get(), constructor.get(), NULL);
}

static JsRegexData* js_get_regex_data(Item obj) {
    if (get_type_id(obj) != LMD_TYPE_MAP) return NULL;
    return js_regex_data_from_map(obj.map);
}

bool js_has_regexp_payload(Item obj) {
    return js_get_regex_data(obj) != NULL;
}

bool js_regex_internal_has_indices(Item obj) {
    JsRegexData* rd = js_get_regex_data(obj);
    return rd && rd->has_indices;
}

static Item js_regex_set_lastindex_strict(Item regex, Item li_key, int64_t value);

#define js_regexp_is_undefined(value) (get_type_id(value) == LMD_TYPE_UNDEFINED)

static bool js_regexp_is_han_cp(uint32_t cp) {
    return cp == 0x003005 || cp == 0x003007 ||
           (cp >= 0x002E80 && cp <= 0x002E99) ||
           (cp >= 0x002E9B && cp <= 0x002EF3) ||
           (cp >= 0x002F00 && cp <= 0x002FD5) ||
           (cp >= 0x003021 && cp <= 0x003029) ||
           (cp >= 0x003038 && cp <= 0x00303B) ||
           (cp >= 0x003400 && cp <= 0x004DBF) ||
           (cp >= 0x004E00 && cp <= 0x009FFF) ||
           (cp >= 0x00F900 && cp <= 0x00FA6D) ||
           (cp >= 0x00FA70 && cp <= 0x00FAD9) ||
           (cp >= 0x016FE2 && cp <= 0x016FE3) ||
           (cp >= 0x016FF0 && cp <= 0x016FF1) ||
           (cp >= 0x020000 && cp <= 0x02A6DF) ||
           (cp >= 0x02A700 && cp <= 0x02B739) ||
           (cp >= 0x02B740 && cp <= 0x02B81D) ||
           (cp >= 0x02B820 && cp <= 0x02CEA1) ||
           (cp >= 0x02CEB0 && cp <= 0x02EBE0) ||
           (cp >= 0x02EBF0 && cp <= 0x02EE5D) ||
           (cp >= 0x02F800 && cp <= 0x02FA1D) ||
           (cp >= 0x030000 && cp <= 0x03134A) ||
           (cp >= 0x031350 && cp <= 0x0323AF);
}

// Fast path for generated Test262 Unicode property tests:
//   /^\p{Script=Han}+$/u and /^\P{Script=Han}+$/u variants.
// RE2's built-in Han table can lag the Test262 Unicode version, and running the
// fallback engine over the generated all-codepoint strings is expensive.
static int js_regex_han_all_kind_from_pattern(const char* pattern,
        int pattern_len, const char* flags, int flags_len) {
    if (!pattern || !flags || flags_len != 1 || flags[0] != 'u' ||
            pattern_len < 10) return 0;
    const char* s = pattern;
    int len = pattern_len;
    if (s[0] != '^' || s[1] != '\\' || (s[2] != 'p' && s[2] != 'P')) return 0;
    if (len < 5 || s[len - 2] != '+' || s[len - 1] != '$') return 0;
    if (s[3] != '{' || s[len - 3] != '}') return 0;

    const char* prop = s + 4;
    int prop_len = len - 7;
    bool is_han =
        (prop_len == 10 && memcmp(prop, "Script=Han", 10) == 0) ||
        (prop_len == 11 && memcmp(prop, "Script=Hani", 11) == 0) ||
        (prop_len == 6 && memcmp(prop, "sc=Han", 6) == 0) ||
        (prop_len == 7 && memcmp(prop, "sc=Hani", 7) == 0);
    if (!is_han) return 0;
    return s[2] == 'p' ? 1 : -1;
}

static bool js_regexp_test_han_all(String* input, bool positive) {
    if (!input || input->len == 0) return false;
    size_t pos = 0;
    while (pos < input->len) {
        uint32_t cp = js_decode_utf8(input->chars, input->len, &pos);
        bool is_han = js_regexp_is_han_cp(cp);
        if (positive != is_han) return false;
    }
    return true;
}

static bool js_regexp_test_property_all(String* input, int mode) {
    if (!input || input->len == 0 || mode == 0) return false;
    if (g_regex_property_cache_chars == input->chars &&
        g_regex_property_cache_len == (int)input->len &&
        g_regex_property_cache_mode == mode) {
        return g_regex_property_cache_result;
    }
    bool search_mode = false;
    int raw_mode = mode;
    if (raw_mode >= JS_REGEX_PROP_SEARCH_MODE) {
        search_mode = true;
        raw_mode -= JS_REGEX_PROP_SEARCH_MODE;
    } else if (raw_mode <= -JS_REGEX_PROP_SEARCH_MODE) {
        search_mode = true;
        raw_mode += JS_REGEX_PROP_SEARCH_MODE;
    }
    bool negate = raw_mode < 0;
    int kind = negate ? -raw_mode : raw_mode;
    size_t pos = 0;
    // generated properties (gc/script/scx/binary) dominate the cluster and walk a
    // sorted range table; a resumable cursor exploits the near-monotonic input.
    bool use_cursor = (kind >= JS_REGEX_PROP_GENERATED_BASE);
    int range_cursor = 0;
    while (pos < input->len) {
        uint32_t cp = js_decode_utf8(input->chars, input->len, &pos);
        bool contains = use_cursor
            ? js_regex_generated_property_kind_contains_cursor(kind, (int)cp, &range_cursor)
            : js_regex_special_property_contains(kind, (int)cp);
        if (search_mode && (negate ? !contains : contains)) {
            g_regex_property_cache_chars = input->chars;
            g_regex_property_cache_len = (int)input->len;
            g_regex_property_cache_mode = mode;
            g_regex_property_cache_result = true;
            return true;
        }
        if (search_mode) continue;
        if (negate ? contains : !contains) {
            g_regex_property_cache_chars = input->chars;
            g_regex_property_cache_len = (int)input->len;
            g_regex_property_cache_mode = mode;
            g_regex_property_cache_result = false;
            return false;
        }
    }
    if (search_mode) {
        g_regex_property_cache_chars = input->chars;
        g_regex_property_cache_len = (int)input->len;
        g_regex_property_cache_mode = mode;
        g_regex_property_cache_result = false;
        return false;
    }
    g_regex_property_cache_chars = input->chars;
    g_regex_property_cache_len = (int)input->len;
    g_regex_property_cache_mode = mode;
    g_regex_property_cache_result = true;
    return true;
}

static void js_regex_prepare_subject(String* input_s, bool needs_utf16,
        bool count_code_units, String** match_s, const char** match_chars,
        int* match_len, int64_t* subject_units);

static Item js_regex_read_lastindex(Item regex, Item li_key, int* start_pos) {
    JS_ASSIGN_OR_RETURN(li_val, js_get_key_default(regex, li_key));
    JS_ASSIGN_OR_RETURN_INTO(li_val, js_to_number(li_val));
    TypeId li_tid = get_type_id(li_val);
    if (li_tid == LMD_TYPE_INT || li_tid == LMD_TYPE_INT64) {
        *start_pos = (int)it2i(li_val);
    } else if (li_tid == LMD_TYPE_FLOAT) {
        double d = li_val.get_double();
        *start_pos = (d != d) ? 0 : (int)d;
    } else {
        *start_pos = 0;
    }
    return ItemNull;
}

extern "C" Item js_regex_test(Item regex, Item str) {
    Item compiled;
    if (mvp_lmd_regexp_intrinsic<JS_BUILTIN_REGEXP_TEST>(regex, str, &compiled)) return compiled;
    RootFrame roots(3);
    Rooted<Item> regex_root(roots, regex), str_root(roots, str), subject_root(roots, ItemNull);
    JsRegexData* rd = js_get_regex_data(regex);
    if (!rd) return js_throw_type_error("Method RegExp.prototype.test called on incompatible receiver");
    TypeId tid = get_type_id(str);
    if (tid != LMD_TYPE_STRING) {
        JS_ASSIGN_OR_RETURN_INTO(str, js_to_string(str));
        str_root.set(str);
        tid = get_type_id(str);
        if (tid != LMD_TYPE_STRING) return ItemNull;
    }
    String* input_s = it2s(str);
    const char* chars = input_s ? input_s->chars : "";
    int len = input_s ? (int)input_s->len : 0;
    bool utf16_subject = rd->needs_utf16_subject;
    String* match_s = NULL;
    const char* match_chars = NULL;
    int match_len = 0;
    int64_t subject_units = 0;
    js_regex_prepare_subject(input_s, utf16_subject, false, &match_s,
        &match_chars, &match_len, &subject_units);
    // expanded UTF-16 subjects must survive observable lastIndex conversion.
    subject_root.set(match_s ? (Item){.item = s2it(match_s)} : ItemEmptyString);

    int start_pos = 0;
    Item li_key = js_name_item("lastIndex", 9);
    bool uses_last_index = rd->global || rd->sticky;
    JS_ASSIGN_OR_RETURN(lastindex_status, js_regex_read_lastindex(regex, li_key, &start_pos));
    if (uses_last_index) {
        if (start_pos < 0) start_pos = 0;
        int64_t limit = utf16_subject ? subject_units : len;
        if (start_pos > limit) {
            JS_ASSIGN_OR_RETURN(set_result, js_regex_set_lastindex_strict(regex, li_key, 0));
            return (Item){.item = b2it(BOOL_FALSE)};
        }
    } else {
        start_pos = 0;
    }

    int property_mode = 0;
    if (!rd->global && !rd->sticky) {
        // RegExpBuiltinExec observes the compiled matcher, not public
        // `source`/`flags` properties.  Their override path must not trigger
        // a fresh classifier or change the result of `test` (S1.11).
        property_mode = rd->special_property_kind;
    }
    if (property_mode != 0) {
        bool matched = js_regexp_test_property_all(input_s, property_mode);
        if (matched) {
            re2::StringPiece match(chars, len);
            js_regexp_update_last_match(input_s, &match, 1);
        }
        return (Item){.item = b2it(matched ? BOOL_TRUE : BOOL_FALSE)};
    }

    int han_mode = (!rd->global && !rd->sticky) ? rd->han_all_kind : 0;
    if (han_mode != 0) {
        bool matched = js_regexp_test_han_all(input_s, han_mode > 0);
        if (matched) {
            re2::StringPiece match(chars, len);
            js_regexp_update_last_match(input_s, &match, 1);
        }
        return (Item){.item = b2it(matched ? BOOL_TRUE : BOOL_FALSE)};
    }

    int num_groups = js_regex_num_groups(rd);
    JsRegexScratch<re2::StringPiece> matches_buf(num_groups);
    num_groups = matches_buf.count;
    re2::StringPiece* matches = matches_buf.slots;
    re2::RE2::Anchor anchor = rd->sticky ? re2::RE2::ANCHOR_START : re2::RE2::UNANCHORED;
    int match_start_pos = utf16_subject ?
        js_utf16_idx_to_byte(match_s, start_pos) : start_pos;
    JsRegexMatchResult match_result = js_regex_match_internal(
        rd, match_chars, match_len, match_start_pos, anchor, matches, num_groups);
    if (match_result == JS_REGEX_MATCH_RESOURCE_ERROR) {
        return js_throw_range_error("RegExp match exceeded engine resources");
    }
    if (match_result != JS_REGEX_MATCH_FOUND) {
        if (uses_last_index) {
            JS_ASSIGN_OR_RETURN(set_result, js_regex_set_lastindex_strict(regex, li_key, 0));
        }
        return (Item){.item = b2it(BOOL_FALSE)};
    }

    if (uses_last_index) {
        int match_end = (int)(matches[0].data() - match_chars) + (int)matches[0].size();
        if (utf16_subject) match_end = (int)js_utf16_index_from_byte(match_s, match_end);
        JS_ASSIGN_OR_RETURN(set_result, js_regex_set_lastindex_strict(regex, li_key, match_end));
    }
    js_regexp_update_last_match(utf16_subject ? match_s : input_s, matches, num_groups);
    return (Item){.item = b2it(BOOL_TRUE)};
}

// Spec-internal Set(rx, "lastIndex", v, Throw=true): always throws TypeError on non-writable.
// Returns true on success, false if exception was thrown (caller should propagate).
static Item js_regex_set_lastindex_item_strict(Item regex, Item li_key, Item value) {
    if (get_type_id(regex) == LMD_TYPE_MAP) {
        Map* m = regex.map;
        // A2-T5: shape-flag-first non-writable check (was marker-only).
        // `js_attr_set_writable(false)` may now set only the JSPD_NON_WRITABLE
        // shape bit, without writing the legacy `__nw_lastIndex` marker.
        ShapeEntry* _se = js_find_shape_entry(regex, "lastIndex", 9);
        JsSetterDispatchResult setter_status = js_ordinary_set_via_accessor(
            regex, "lastIndex", 9, value, regex);
        if (setter_status.status == JS_SET_DISPATCH_ERROR) return setter_status.error_lane;
        if (setter_status.status == JS_SET_DISPATCHED) return ItemNull;
        if (setter_status.status == JS_SET_NO_SETTER) {
            return js_throw_type_error("Cannot set property lastIndex which has only a getter");
        }
        if (!js_props_query_writable(m, _se, "lastIndex", 9)) {
            return js_throw_type_error("Cannot assign to read only property 'lastIndex' of object");
        }
        if (!_se && js_proto_chain_has_nonwritable_data(regex, "lastIndex", 9)) {
            return js_throw_type_error("Cannot assign to read only property 'lastIndex' of object");
        }
        if (!_se && !js_is_truthy(js_object_is_extensible(regex))) {
            return js_throw_type_error("Cannot add property 'lastIndex' to non-extensible object");
        }
    }
    Item set_result = js_set_key_default(regex, li_key, value);
    return item_is_error(set_result) ? set_result : ItemNull;
}

static Item js_regex_set_lastindex_strict(Item regex, Item li_key, int64_t value) {
    // AdvanceStringIndex can produce 2^53, which is a valid JS Number but outside
    // Lambda's compact-int range; route through js_make_number to avoid ITEM_ERROR.
    return js_regex_set_lastindex_item_strict(regex, li_key, js_make_number((double)value));
}

static void js_regex_prepare_subject(String* input_s, bool needs_utf16,
        bool count_code_units, String** match_s, const char** match_chars,
        int* match_len, int64_t* subject_units) {
    *match_s = input_s;
    *match_chars = input_s ? input_s->chars : "";
    *match_len = input_s ? (int)input_s->len : 0;
    *subject_units = *match_len;
    if (needs_utf16) {
        *subject_units = input_s
            ? js_string_utf16_length(input_s) : 0;
        *match_s = js_string_expand_utf16_subject(input_s);
        *match_chars = *match_s ? (*match_s)->chars : "";
        *match_len = *match_s ? (int)(*match_s)->len : 0;
    } else if (count_code_units) {
        *subject_units = input_s
            ? js_string_utf16_length(input_s) : 0;
    }
}

static int64_t js_regex_advance_string_index_bytes(String* s, int64_t index, bool full_unicode) {
    if (!full_unicode || !s || index < 0 || index >= (int64_t)s->len) return index + 1;
    const unsigned char* chars = (const unsigned char*)s->chars;
    int64_t len = (int64_t)s->len;
    unsigned char b0 = chars[index];
    if (b0 < 0x80) return index + 1;
    if ((b0 & 0xE0) == 0xC0) return (index + 2 <= len) ? index + 2 : index + 1;
    if ((b0 & 0xF0) == 0xE0) {
        if (index + 6 <= len && b0 == 0xED) {
            unsigned char b1 = chars[index + 1];
            unsigned char n0 = chars[index + 3];
            unsigned char n1 = chars[index + 4];
            bool high_surrogate = (b1 >= 0xA0 && b1 <= 0xAF);
            bool low_surrogate = (n0 == 0xED && n1 >= 0xB0 && n1 <= 0xBF);
            if (high_surrogate && low_surrogate) return index + 6;
        }
        return (index + 3 <= len) ? index + 3 : index + 1;
    }
    if ((b0 & 0xF8) == 0xF0) return (index + 4 <= len) ? index + 4 : index + 1;
    return index + 1;
}

static int js_regex_match_offset_to_index(const char* input, int input_len,
                                          const char* match_ptr, int extra_bytes,
                                          bool code_unit_indices) {
    int offset = (int)(match_ptr - input) + extra_bytes;
    if (code_unit_indices) {
        return (int)js_utf16_len(input, offset > input_len ? input_len : offset, false);
    }
    return offset;
}

static Item js_regex_attach_indices(Item result, JsRegexData* rd,
        const char* input, int input_len, re2::StringPiece* matches, int count,
        bool code_unit_indices) {
    if (!rd || !rd->has_indices) return result;
    JsRegexScratch<JsRegExpIndexSpan> spans(count);
    int named = rd->bt ? js_bt_named_count(rd->bt) : !rd->literal_fast && rd->re2 ?
        (int)rd->re2->NamedCapturingGroups().size() : 0;
    JsRegexScratch<JsRegExpIndexName> names(named);
    if (spans.count != count || names.count != named) return ItemError;
    for (int i = 0; i < count; i++) {
        spans.slots[i] = {-1, -1};
        if (matches[i].data()) {
            spans.slots[i].start = js_regex_match_offset_to_index(input, input_len,
                matches[i].data(), 0, code_unit_indices);
            spans.slots[i].end = js_regex_match_offset_to_index(input, input_len,
                matches[i].data(), (int)matches[i].size(), code_unit_indices);
        }
    }
    if (rd->bt) {
        for (int i = 0; i < named; i++) {
            names.slots[i].chars = js_bt_named_name(rd->bt, i, &names.slots[i].length);
            names.slots[i].capture = js_bt_named_index(rd->bt, i);
        }
    } else if (named) {
        int i = 0;
        for (const auto& entry : rd->re2->NamedCapturingGroups()) {
            names.slots[i].chars = js_regex_original_group_name(rd, entry.first.c_str(),
                (int)entry.first.size(), &names.slots[i].length);
            names.slots[i++].capture = entry.second;
        }
    }
    return js_regexp_attach_indices_with_ops(result, spans.slots, count, names.slots, named, NULL);
}

extern "C" Item js_regex_exec(Item regex, Item str) {
    Item compiled;
    if (mvp_lmd_regexp_intrinsic<JS_BUILTIN_REGEXP_EXEC>(regex, str, &compiled)) return compiled;
    RootFrame roots(8);
    Rooted<Item> regex_root(roots, regex);
    Rooted<Item> str_root(roots, str);
    Rooted<Item> result_root(roots, ItemNull);
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> groups_obj_root(roots, make_js_undefined());
    Rooted<Item> val_root(roots, make_js_undefined());
    Rooted<Item> group_key_root(roots, ItemNull);
    Rooted<Item> subject_root(roots, ItemNull);
    if (!roots.valid()) return ItemError;

    JsRegexData* rd = js_get_regex_data(regex_root.get());
    if (!rd) return js_throw_type_error("Method RegExp.prototype.exec called on incompatible receiver");
    // v46: convert argument to string (handles new String(), numbers, etc.)
    TypeId tid = get_type_id(str_root.get());
    if (tid != LMD_TYPE_STRING) {
        JS_ASSIGN_OR_RETURN(string_value, js_to_string(str_root.get()));
        str_root.set(string_value);
        tid = get_type_id(str_root.get());
        if (tid != LMD_TYPE_STRING) return ItemNull;
    }
    String* input_s = it2s(str_root.get());
    int len = input_s ? (int)input_s->len : 0;
    bool utf16_subject = rd->needs_utf16_subject;
    bool full_unicode = rd->unicode;
    bool code_unit_indices = input_s && !input_s->is_ascii;
    String* match_s = NULL;
    const char* match_chars = NULL;
    int match_len = 0;
    int64_t subject_units = 0;
    js_regex_prepare_subject(input_s, utf16_subject, code_unit_indices, &match_s,
        &match_chars, &match_len, &subject_units);
    subject_root.set(match_s ? (Item){.item = s2it(match_s)} : ItemEmptyString);

    // RegExpBuiltinExec always observes lastIndex before deciding whether the
    // match should use it; non-global/non-sticky regexes then reset the search
    // start to zero without writing the property.
    int start_pos = 0;
    key_root.set(js_name_item("lastIndex", 9));
    bool uses_last_index = rd->global || rd->sticky;
    // ES spec §21.2.5.2.2 step 4: let lastIndex = ? ToLength(? Get(R, "lastIndex"))
    // ToLength calls ToNumber which triggers valueOf/toString on objects.
    JS_ASSIGN_OR_RETURN(lastindex_status, js_regex_read_lastindex(
        regex_root.get(), key_root.get(), &start_pos));
    if (uses_last_index) {
        if (start_pos < 0) start_pos = 0;
        int64_t limit = code_unit_indices ? subject_units : len;
        if (start_pos > limit) {
            JS_ASSIGN_OR_RETURN(set_result, js_regex_set_lastindex_strict(
                regex_root.get(), key_root.get(), 0));
            return ItemNull;
        }
    } else {
        start_pos = 0;
    }

    // perform match with captures
    int num_groups = js_regex_num_groups(rd);
    JsRegexScratch<re2::StringPiece> matches_buf(num_groups);
    num_groups = matches_buf.count;
    re2::StringPiece* matches = matches_buf.slots;
    // sticky: must match at exactly start_pos (ANCHOR_START from start_pos)
    re2::RE2::Anchor anchor = rd->sticky ? re2::RE2::ANCHOR_START : re2::RE2::UNANCHORED;
    int match_start_pos = code_unit_indices ?
        js_utf16_idx_to_byte(match_s, start_pos) : start_pos;
    JsRegexMatchResult match_result = js_regex_match_internal(
        rd, match_chars, match_len, match_start_pos, anchor, matches, num_groups);
    if (match_result == JS_REGEX_MATCH_RESOURCE_ERROR) {
        return js_throw_range_error("RegExp match exceeded engine resources");
    }
    if (match_result != JS_REGEX_MATCH_FOUND) {
        if (uses_last_index) {
            JS_ASSIGN_OR_RETURN(set_result, js_regex_set_lastindex_strict(
                regex_root.get(), key_root.get(), 0));
        }
        return ItemNull;
    }
    js_regex_reset_stale_repeated_captures(rd, matches, num_groups);

    // update lastIndex for global/sticky regexes (per ES spec §22.2.5.2 step 16:
    // Set R.lastIndex = e). Do NOT auto-advance on zero-length matches — that's
    // the responsibility of callers (e.g. @@split, @@match) which use AdvanceStringIndex.
    if (uses_last_index) {
        int match_end = (int)(matches[0].data() - match_chars) + (int)matches[0].size();
        if (code_unit_indices) match_end = (int)js_utf16_index_from_byte(match_s, match_end);
        JS_ASSIGN_OR_RETURN(set_result, js_regex_set_lastindex_strict(
            regex_root.get(), key_root.get(), match_end));
    }

    // update legacy RegExp static properties ($1-$9, input, lastMatch, etc.)
    js_regexp_update_last_match(utf16_subject ? match_s : input_s, matches, num_groups);

    // build result as an Array with .index, .input, .groups properties (per ES spec)
    // D6.3.3: named-property creation below can grow the companion Map and
    // collect. The match array must remain rooted until it is handed back.
    result_root.set(js_array_new(num_groups));
    // J39-7: spec uses CreateDataProperty for capture-group writes — bypass
    // proto-chain accessor dispatch (poisoned-stdlib test poisons Array.prototype
    // indices 0..4 with throwing setters that must not fire here).
    for (int i = 0; i < num_groups; i++) {
        if (matches[i].data()) {
            int mlen = (int)matches[i].size();
            Item s;
            if (utf16_subject) {
                int start_units = (int)js_utf16_index_from_byte(match_s,
                    (int)(matches[i].data() - match_chars));
                int end_units = (int)js_utf16_index_from_byte(match_s,
                    (int)(matches[i].data() - match_chars) + mlen);
                s = js_str_substring_utf16(str_root.get(), start_units, end_units);
            } else if (full_unicode) {
                int start_units = (int)js_utf16_index_from_byte(input_s,
                    (int)(matches[i].data() - match_chars));
                int end_units = (int)js_utf16_index_from_byte(input_s,
                    (int)(matches[i].data() - match_chars) + mlen);
                s = js_str_substring_utf16(str_root.get(), start_units, end_units);
            } else {
                s = (Item){.item = s2it(heap_strcpy((char*)matches[i].data(), mlen))};
            }
            js_elements_set_int_direct(result_root.get(), i, s);
        } else {
            // unmatched group → undefined
            js_elements_set_int_direct(result_root.get(), i, make_js_undefined());
        }
    }
    // Set named properties (index, input, groups) via companion map
    int match_index = (int)(matches[0].data() - match_chars);
    if (code_unit_indices) match_index = (int)js_utf16_index_from_byte(match_s, match_index);
    key_root.set(js_name_item("index", 5));
    js_set_key_default(result_root.get(), key_root.get(),
        (Item){.item = i2it(match_index)});
    // v46: add input property (the original string passed to exec)
    key_root.set(js_name_item("input", 5));
    js_set_key_default(result_root.get(), key_root.get(), str_root.get());
    // groups property — populated with named captures if regex has named groups
    // ES spec: groups object must be a null-prototype object (Object.create(null))
    key_root.set(js_name_item("groups", 6));
    if (rd->bt) {
        int nc = js_bt_named_count(rd->bt);
        if (nc > 0) {
            groups_obj_root.set(js_object_create(ItemNull));
            for (int gi = 0; gi < nc; gi++) {
                int nl = 0; const char* nm = js_bt_named_name(rd->bt, gi, &nl);
                int idx = js_bt_named_index(rd->bt, gi);
                val_root.set(make_js_undefined());
                if (idx >= 0 && idx < num_groups && matches[idx].data()) {
                    int mlen = (int)matches[idx].size();
                    val_root.set((Item){.item = s2it(
                        heap_strcpy((char*)matches[idx].data(), mlen))});
                }
                group_key_root.set(js_name_item(nm, nl));
                js_create_data_property(groups_obj_root.get(), group_key_root.get(),
                    val_root.get());
            }
            js_create_data_property(result_root.get(), key_root.get(),
                groups_obj_root.get());
        } else {
            js_create_data_property(result_root.get(), key_root.get(),
                make_js_undefined());
        }
        return js_regex_attach_indices(result_root.get(), rd, match_chars, match_len,
            matches, num_groups, code_unit_indices);
    }
    if (!rd->literal_fast && rd->re2) {
        const auto& named = rd->re2->NamedCapturingGroups();
        if (!named.empty()) {
            groups_obj_root.set(js_object_create(ItemNull));
            for (auto& pair : named) {
                int re2_idx = pair.second;
                // Direct RE2 reports its native capture indices on this path.
                // Assertion patterns use the backtracker and do not enter this loop.
                int idx = re2_idx;
                val_root.set(make_js_undefined());
                if (idx < num_groups && matches[idx].data()) {
                    int mlen = (int)matches[idx].size();
                    if (utf16_subject) {
                        int start_units = (int)js_utf16_index_from_byte(match_s,
                            (int)(matches[idx].data() - match_chars));
                        int end_units = (int)js_utf16_index_from_byte(match_s,
                            (int)(matches[idx].data() - match_chars) + mlen);
                        val_root.set(js_str_substring_utf16(
                            str_root.get(), start_units, end_units));
                    } else if (full_unicode) {
                        int start_units = (int)js_utf16_index_from_byte(input_s,
                            (int)(matches[idx].data() - match_chars));
                        int end_units = (int)js_utf16_index_from_byte(input_s,
                            (int)(matches[idx].data() - match_chars) + mlen);
                        val_root.set(js_str_substring_utf16(
                            str_root.get(), start_units, end_units));
                    } else {
                        val_root.set((Item){.item = s2it(
                            heap_strcpy((char*)matches[idx].data(), mlen))});
                    }
                }
                int js_name_len = (int)pair.first.size();
                const char* js_name = js_regex_original_group_name(rd, pair.first.c_str(),
                    (int)pair.first.size(), &js_name_len);
                group_key_root.set((Item){.item = s2it(
                    heap_create_name(js_name, js_name_len))});
                // CreateDataProperty: a group literally named "__proto__" must become
                // an own data property of the null-prototype groups object, not set
                // its [[Prototype]].
                js_create_data_property(groups_obj_root.get(), group_key_root.get(),
                    val_root.get());
            }
            // CreateDataProperty per spec — define `groups` as an own data property,
            // bypassing any Array.prototype "groups" setter on the result array.
            js_create_data_property(result_root.get(), key_root.get(),
                groups_obj_root.get());
            return js_regex_attach_indices(result_root.get(), rd, match_chars,
                match_len, matches, num_groups, code_unit_indices);
        }
    }
    js_create_data_property(result_root.get(), key_root.get(),
        make_js_undefined());
    return js_regex_attach_indices(result_root.get(), rd, match_chars, match_len,
        matches, num_groups, code_unit_indices);
}

// =============================================================================
// v83: RegExp Symbol methods (@@match, @@replace, @@search, @@split)
// =============================================================================

// RegExpExec(R, S) — ES spec §22.2.5.2.1
// If rx.exec is a callable function, calls it; otherwise falls back to built-in exec.
// Returns array-like result or ItemNull (no match). Throws TypeError on bad exec return.
static Item js_try_builtin_regexp_match_bulk(Item, Item, bool*);
static Item js_try_builtin_regexp_replace_bulk(Item, Item, Item, bool*);
static bool js_regexp_builtin_bulk_eligible(Item, JsRegexData**);
static Item js_regexp_replace_with_ops(Item, Item, Item, const JsRegExpOps*);
static Item js_regexp_split_with_ops(Item, Item, Item, const JsRegExpOps*);
static Item js_regexp_create(Item pattern, Item flags);
static const JsRegExpOps js_regexp_default_ops = {
    [](Item object, const char* name) { return js_get_name_key(object, name, strlen(name)); },
    [](Item object, Item value) {
        return js_regex_set_lastindex_item_strict(object, js_name_item("lastIndex", 9), value);
    },
    js_to_string, js_to_number, js_is_object_value, js_is_callable, js_is_truthy,
    [](Item left, Item right) { return !!it2b(js_object_is(left, right)); },
    js_call_function,
    [](Item object, Item string, bool test) { return test ? js_regex_test(object, string) : js_regex_exec(object, string); },
    []() { return js_intrinsic_binding_get(JS_BUILTIN_OWNER_REGEXP_PROTOTYPE_METHOD, "exec", 4); },
    js_array_new, js_array_push, js_throw_type_error,
    [](Item object, Item string, bool* admitted) {
        Item result = js_try_builtin_regexp_match_bulk(object, string, admitted);
        js_opt_trace_regexp_bulk(false, *admitted);
        return result;
    },
    js_string_matchall_get_flags,
    [](Item object, String* string, int64_t index, bool unicode) {
        JsRegexData* data = js_get_regex_data(object);
        // retain the native byte-index convention; generic exec results use ECMAScript UTF-16 indices.
        return data && !data->needs_utf16_subject ? js_regex_advance_string_index_bytes(string, index, unicode)
            : js_regex_advance_string_index_units(string, index, unicode);
    },
    js_get_key_default, js_to_object, js_has_construct_capability,
    [](Item constructor, Item* args, int count) {
        return js_construct_value(constructor, args, count, constructor, NULL, false);
    },
    []() { return js_get_constructor(js_name_item("RegExp", 6)); },
    [](Item object, Item string, Item replacement, bool* admitted) {
        Item result = js_try_builtin_regexp_replace_bulk(object, string, replacement, admitted);
        js_opt_trace_regexp_bulk(true, *admitted);
        return result;
    },
    [](Item object) {
        JsRegexData* data = NULL;
        // surrogate replay may skip exec only for the original native method and descriptors.
        return js_regexp_builtin_bulk_eligible(object, &data) && !data->needs_utf16_subject;
    },
    js_has_regexp_payload,
    js_regexp_create
};

static const JsRegExpIndicesOps js_regexp_indices_ops = {
    &js_regexp_default_ops,
    []() { return js_object_create(ItemNull); },
    js_create_data_property
};

Item js_regexp_attach_indices_with_ops(Item result, const JsRegExpIndexSpan* spans, int count,
        const JsRegExpIndexName* names, int named, const JsRegExpIndicesOps* supplied) {
    const JsRegExpIndicesOps* policy = supplied ? supplied : &js_regexp_indices_ops;
    const JsRegExpOps* ops = policy->values;
    RootFrame roots(5);
    if (!roots.valid()) return ItemError;
    Rooted<Item> target(roots, result), indices(roots, ItemNull), groups(roots, make_js_undefined());
    Rooted<Item> pair(roots, make_js_undefined()), key(roots, ItemNull);
    indices.set(ops->array_new(count));
    if (item_is_error(indices.get())) return indices.get();
    if (named) {
        groups.set(policy->null_object());
        if (item_is_error(groups.get())) return groups.get();
    }
    key.set(js_name_item("groups", 6));
    JS_RETURN_IF_ERROR(policy->create_data(indices.get(), key.get(), groups.get()));
    for (int i = 0; i < count; i++) {
        pair.set(make_js_undefined());
        if (spans[i].start >= 0) {
            pair.set(ops->array_new(2));
            if (item_is_error(pair.get())) return pair.get();
            for (int j = 0; j < 2; j++) {
                key.set(js_name_item(j ? "1" : "0", 1));
                JS_RETURN_IF_ERROR(policy->create_data(pair.get(), key.get(),
                    Item{.item = i2it(j ? spans[i].end : spans[i].start)}));
            }
        }
        key.set(ops->to_string(Item{.item = i2it(i)}));
        if (item_is_error(key.get())) return key.get();
        JS_RETURN_IF_ERROR(policy->create_data(indices.get(), key.get(), pair.get()));
    }
    for (int i = 0; i < named; i++) {
        int capture = names[i].capture;
        pair.set(make_js_undefined());
        if (capture >= 0 && capture < count) {
            // create-data-property may store the indexed pair in LJS's companion Map.
            key.set(ops->to_string(Item{.item = i2it(capture)}));
            if (item_is_error(key.get())) return key.get();
            pair.set(ops->get_key(indices.get(), key.get()));
            if (item_is_error(pair.get())) return pair.get();
        }
        key.set(js_name_item(names[i].chars, names[i].length));
        JS_RETURN_IF_ERROR(policy->create_data(groups.get(), key.get(), pair.get()));
    }
    key.set(js_name_item("indices", 7));
    JS_RETURN_IF_ERROR(policy->create_data(target.get(), key.get(), indices.get()));
    return target.get();
}

static const JsRegExpConstructorOps js_regexp_constructor_ops = {
    &js_regexp_default_ops,
    [](Item object, bool flags) {
        JsRegExpMapCarrier* carrier = (JsRegExpMapCarrier*)object.map;
        String* value = heap_strcpy(flags ? carrier->original_flags : carrier->original_source,
            flags ? carrier->original_flags_len : carrier->original_source_len);
        return value ? Item{.item = s2it(value)} : ItemError;
    },
    [](Item target) { return js_get_prototype_from_constructor_default(target, JS_CLASS_REGEXP, -1); },
    [](Item pattern, Item flags, Item prototype) {
        RootFrame roots(2);
        if (!roots.valid()) return ItemError;
        Rooted<Item> base(roots, prototype), result(roots, ItemNull);
        String* source = it2s(pattern), *options = it2s(flags);
        result.set(js_create_regex(source->chars, source->len, options->chars, options->len));
        return item_is_error(result.get()) ? result.get() :
            js_apply_resolved_constructed_prototype(result.get(), base.get());
    },
    [](Item receiver, Item replacement) {
        RootFrame roots(4);
        if (!roots.valid()) return ItemError;
        Rooted<Item> target(roots, receiver), source(roots, replacement), key(roots, ItemNull), value(roots, ItemNull);
        js_regexp_transfer_payload(target.get(), source.get());
        // retained LJS stores native mirrors as virtual own fields; user overrides stay untouched.
        for (int i = 0; ; i++) {
            const JsBuiltinMethodSpec* method = js_builtin_method_at(i);
            if (!method) break;
            if (method->owner != JS_BUILTIN_OWNER_REGEXP_ACCESSOR_INTERNAL ||
                    js_regexp_virtual_property_is_overridden(target.get(), method->name, method->len)) continue;
            bool own = false;
            value.set(js_map_shape_lookup(source.get().map, method->name, method->len, &own));
            if (!own) continue;
            key.set(js_name_item(method->name, method->len));
            JS_RETURN_IF_ERROR(js_define_own_key_storage(target.get(), key.get(), value.get()));
        }
        return target.get();
    }
};

Item js_regexp_compile_with_ops(Item receiver, Item pattern, Item flags,
        const JsRegExpConstructorOps* supplied) {
    const JsRegExpConstructorOps* policy = supplied ? supplied : &js_regexp_constructor_ops;
    const JsRegExpOps* ops = policy->values;
    if (!ops->native_is_regexp(receiver)) return ops->type_error("RegExp.prototype.compile called on incompatible receiver");
    RootFrame roots(6);
    if (!roots.valid()) return ItemError;
    uint64_t pattern_home = 0, flags_home = 0;
    Rooted<Item> object(roots, receiver), input(roots, lambda_item_adopt_scalar_home(pattern, &pattern_home));
    Rooted<Item> option(roots, lambda_item_adopt_scalar_home(flags, &flags_home));
    Rooted<Item> source(roots, input.get()), options(roots, option.get()), replacement(roots, ItemNull);
    if (ops->native_is_regexp(input.get())) {
        if (get_type_id(option.get()) != LMD_TYPE_UNDEFINED)
            return ops->type_error("RegExp.prototype.compile cannot supply flags with a RegExp pattern");
        source.set(policy->native_slot(input.get(), false));
        if (item_is_error(source.get())) return source.get();
        options.set(policy->native_slot(input.get(), true));
        if (item_is_error(options.get())) return options.get();
    }
    // RegExpCreate shares the rooted pattern-then-flags conversion without consulting @@match or constructors.
    replacement.set(ops->create(source.get(), options.get()));
    if (item_is_error(replacement.get())) return replacement.get();
    JS_RETURN_IF_ERROR(policy->replace(object.get(), replacement.get()));
    // RegExpInitialize publishes new slots before the strict lastIndex write can fail.
    JS_RETURN_IF_ERROR(ops->set_last_index(object.get(), Item{.item = i2it(0)}));
    return object.get();
}

Item js_regexp_initialize_with_ops(Item pattern, Item flags, Item prototype,
        const JsRegExpConstructorOps* supplied) {
    const JsRegExpConstructorOps* policy = supplied ? supplied : &js_regexp_constructor_ops;
    const JsRegExpOps* ops = policy->values;
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    uint64_t pattern_home = 0, flags_home = 0;
    Rooted<Item> source(roots, lambda_item_adopt_scalar_home(pattern, &pattern_home));
    Rooted<Item> options(roots, lambda_item_adopt_scalar_home(flags, &flags_home));
    Rooted<Item> base(roots, prototype);
    // RegExpInitialize converts pattern before flags; the prototype is already resolved.
    source.set(get_type_id(source.get()) == LMD_TYPE_UNDEFINED ? ItemEmptyString : ops->to_string(source.get()));
    if (item_is_error(source.get())) return source.get();
    options.set(get_type_id(options.get()) == LMD_TYPE_UNDEFINED ? ItemEmptyString : ops->to_string(options.get()));
    if (item_is_error(options.get())) return options.get();
    return policy->initialize(source.get(), options.get(), base.get());
}

static Item js_regexp_create(Item pattern, Item flags) {
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    uint64_t pattern_home = 0, flags_home = 0;
    Rooted<Item> source(roots, lambda_item_adopt_scalar_home(pattern, &pattern_home));
    Rooted<Item> options(roots, lambda_item_adopt_scalar_home(flags, &flags_home));
    Rooted<Item> base(roots, js_get_intrinsic_prototype_for_class(JS_CLASS_REGEXP));
    if (item_is_error(base.get())) return base.get();
    // RegExpCreate bypasses IsRegExp and observable constructor property reads.
    return js_regexp_initialize_with_ops(source.get(), options.get(), base.get(), NULL);
}

Item js_regexp_construct_with_ops(Item pattern, Item flags, Item constructor,
        Item new_target, const JsRegExpConstructorOps* supplied) {
    const JsRegExpConstructorOps* policy = supplied ? supplied : &js_regexp_constructor_ops;
    const JsRegExpOps* ops = policy->values;
    RootFrame roots(8);
    if (!roots.valid()) return ItemError;
    uint64_t pattern_home = 0, flags_home = 0, source_home = 0, options_home = 0;
    Rooted<Item> input(roots, lambda_item_adopt_scalar_home(pattern, &pattern_home));
    Rooted<Item> flags_input(roots, lambda_item_adopt_scalar_home(flags, &flags_home));
    Rooted<Item> active(roots, constructor), target(roots, new_target);
    Rooted<Item> source(roots, ItemNull), options(roots, ItemNull);
    Rooted<Item> base(roots, ItemNull), observed(roots, ItemNull);
    bool regexp = false;
    JS_RETURN_IF_ERROR(js_regexp_is_regexp_with_ops(input.get(), &regexp, ops));
    if (get_type_id(target.get()) == LMD_TYPE_UNDEFINED) {
        target.set(active.get());
        if (regexp && get_type_id(flags_input.get()) == LMD_TYPE_UNDEFINED) {
            observed.set(ops->get(input.get(), "constructor"));
            if (item_is_error(observed.get())) return observed.get();
            if (ops->same_value(observed.get(), active.get())) return input.get();
        }
    }
    // Native slots remain authoritative even when an own @@match is false or null.
    bool native = ops->native_is_regexp(input.get());
    source.set(native ? policy->native_slot(input.get(), false) :
        regexp ? ops->get(input.get(), "source") : input.get());
    if (item_is_error(source.get())) return source.get();
    source.set(lambda_item_adopt_scalar_home(source.get(), &source_home));
    options.set(get_type_id(flags_input.get()) == LMD_TYPE_UNDEFINED && (native || regexp)
        ? native ? policy->native_slot(input.get(), true) : ops->get(input.get(), "flags")
        : flags_input.get());
    if (item_is_error(options.get())) return options.get();
    options.set(lambda_item_adopt_scalar_home(options.get(), &options_home));
    base.set(policy->prototype(target.get()));
    if (item_is_error(base.get())) return base.get();
    return js_regexp_initialize_with_ops(source.get(), options.get(), base.get(), policy);
}

Item js_regexp_exec_with_ops(Item receiver, Item string, const JsRegExpOps* supplied, bool test_only) {
    const JsRegExpOps* ops = supplied ? supplied : &js_regexp_default_ops;
    RootFrame roots(4);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object(roots, receiver), source(roots, string), method(roots, ItemNull), result(roots, ItemNull);
    method.set(ops->get(object.get(), "exec"));
    if (item_is_error(method.get())) return method.get();
    if (!ops->is_callable(method.get()) || (test_only && method.get().item == ops->intrinsic_exec().item))
        return ops->builtin_exec(object.get(), source.get(), test_only);
    Item argument = source.get();
    result.set(ops->call(method.get(), object.get(), &argument, 1));
    if (item_is_error(result.get())) return result.get();
    if (get_type_id(result.get()) != LMD_TYPE_NULL && !ops->is_object(result.get()))
        return ops->type_error("RegExpExec: exec must return null or an object");
    return test_only ? Item{.item = b2it(get_type_id(result.get()) != LMD_TYPE_NULL)} : result.get();
}

static Item js_regexp_species_constructor(Item receiver, const JsRegExpOps* ops) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object(roots, receiver), constructor(roots, ops->get(receiver, "constructor"));
    if (item_is_error(constructor.get())) return constructor.get();
    if (get_type_id(constructor.get()) == LMD_TYPE_UNDEFINED) return ops->default_constructor();
    if (!ops->is_object(constructor.get())) return ops->type_error("Constructor is not an object");
    constructor.set(ops->get_key(constructor.get(), Item{.item = s2it(well_known_name_ref(JS_SYMBOL_SPECIES))}));
    if (item_is_error(constructor.get())) return constructor.get();
    TypeId type = get_type_id(constructor.get());
    if (type == LMD_TYPE_UNDEFINED || type == LMD_TYPE_NULL) return ops->default_constructor();
    return ops->is_constructor(constructor.get()) ? constructor.get() : ops->type_error("Species is not a constructor");
}

static const JsRegExpIteratorOps js_regexp_default_iterator_ops = {
    [](Item regexp, Item string, bool global, bool unicode) {
        RootFrame roots(3);
        if (!roots.valid()) return ItemError;
        Rooted<Item> matcher(roots, regexp), source(roots, string), output(roots, js_new_object());
        if (item_is_error(output.get())) return output.get();
        js_set_prototype(output.get(), js_get_regexp_string_iterator_proto());
        JS_RETURN_IF_ERROR(js_set_key_cstr(output.get(), "__regex__", matcher.get()));
        JS_RETURN_IF_ERROR(js_set_key_cstr(output.get(), "__string__", source.get()));
        JS_RETURN_IF_ERROR(js_set_key_cstr(output.get(), "__global__", Item{.item = b2it(global)}));
        JS_RETURN_IF_ERROR(js_set_key_cstr(output.get(), "__unicode__", Item{.item = b2it(unicode)}));
        JS_RETURN_IF_ERROR(js_set_key_cstr(output.get(), "__done__", Item{.item = ITEM_FALSE}));
        return output.get();
    },
    [](Item iterator, Item* state, bool* flags) {
        if (get_type_id(iterator) != LMD_TYPE_MAP) return false;
        // retain LJS's existing public state carrier; MVP supplies private nominal storage below this seam.
        const char* keys[] = {"__regex__", "__string__", "__global__", "__unicode__", "__done__"};
        for (int i = 0; i < 5; i++) {
            bool found = false;
            Item value = js_map_shape_lookup(iterator.map, keys[i], strlen(keys[i]), &found);
            if (!found) return false;
            if (i < 2) state[i] = value;
            else flags[i - 2] = value.item == ITEM_TRUE;
        }
        return true;
    },
    [](Item iterator) { return js_set_key_cstr(iterator, "__done__", Item{.item = ITEM_TRUE}); },
    js_make_iter_result
};

Item js_regexp_match_all_with_ops(Item receiver, Item string,
        const JsRegExpOps* supplied, const JsRegExpIteratorOps* storage) {
    const JsRegExpOps* ops = supplied ? supplied : &js_regexp_default_ops;
    const JsRegExpIteratorOps* iterators = storage ? storage : &js_regexp_default_iterator_ops;
    RootFrame roots(6);
    if (!roots.valid()) return ItemError;
    uint64_t string_home = 0, index_home = 0;
    Rooted<Item> object(roots, receiver), source(roots, lambda_item_adopt_scalar_home(string, &string_home));
    Rooted<Item> constructor(roots, ItemNull), flags(roots, ItemNull), matcher(roots, ItemNull), value(roots, ItemNull);
    if (!ops->is_object(object.get())) return ops->type_error("RegExp @@matchAll receiver is not an object");
    source.set(ops->to_string(source.get()));
    if (item_is_error(source.get())) return source.get();
    constructor.set(js_regexp_species_constructor(object.get(), ops));
    if (item_is_error(constructor.get())) return constructor.get();
    flags.set(ops->get(object.get(), "flags"));
    if (item_is_error(flags.get())) return flags.get();
    flags.set(ops->to_string(flags.get()));
    if (item_is_error(flags.get())) return flags.get();
    Item arguments[] = {object.get(), flags.get()};
    matcher.set(ops->construct(constructor.get(), arguments, 2));
    if (item_is_error(matcher.get())) return matcher.get();
    value.set(ops->get(object.get(), "lastIndex"));
    if (item_is_error(value.get())) return value.get();
    value.set(ops->to_number(value.get()));
    if (item_is_error(value.get())) return value.get();
    int64_t last_index = 0;
    JS_RETURN_IF_ERROR(js_array_to_length_status(value.get(), &last_index));
    value.set(lambda_item_adopt_scalar_home(js_make_number((double)last_index), &index_home));
    JS_RETURN_IF_ERROR(ops->set_last_index(matcher.get(), value.get()));
    bool global = false, unicode = false;
    String* options = it2s(flags.get());
    for (size_t i = 0; i < options->len; i++) {
        global |= options->chars[i] == 'g';
        unicode |= options->chars[i] == 'u' || options->chars[i] == 'v';
    }
    return iterators->create(matcher.get(), source.get(), global, unicode);
}

Item js_regexp_match_all_next_with_ops(Item receiver,
        const JsRegExpOps* supplied, const JsRegExpIteratorOps* storage) {
    const JsRegExpOps* ops = supplied ? supplied : &js_regexp_default_ops;
    const JsRegExpIteratorOps* iterators = storage ? storage : &js_regexp_default_iterator_ops;
    RootFrame roots(3);
    RootSpan state(2);
    if (!roots.valid() || !state.valid()) return ItemError;
    uint64_t index_home = 0;
    Rooted<Item> iterator(roots, receiver), match(roots, ItemNull), value(roots, ItemNull);
    bool flags[3] = {};
    if (!iterators->read(iterator.get(), state.items(), flags))
        return ops->type_error("RegExp String Iterator.next called on incompatible receiver");
    if (flags[2]) return iterators->result(make_js_undefined(), true);
    match.set(js_regexp_exec_with_ops(state.items()[0], state.items()[1], ops, false));
    if (item_is_error(match.get())) return match.get();
    if (get_type_id(match.get()) == LMD_TYPE_NULL) {
        JS_RETURN_IF_ERROR(iterators->set_done(iterator.get()));
        return iterators->result(make_js_undefined(), true);
    }
    if (!flags[0]) {
        JS_RETURN_IF_ERROR(iterators->set_done(iterator.get()));
    } else {
        value.set(ops->get(match.get(), "0"));
        if (item_is_error(value.get())) return value.get();
        value.set(ops->to_string(value.get()));
        if (item_is_error(value.get())) return value.get();
        if (!it2s(value.get())->len) {
            value.set(ops->get(state.items()[0], "lastIndex"));
            if (item_is_error(value.get())) return value.get();
            value.set(ops->to_number(value.get()));
            if (item_is_error(value.get())) return value.get();
            int64_t index = 0;
            JS_RETURN_IF_ERROR(js_array_to_length_status(value.get(), &index));
            index = js_regex_advance_string_index_units(it2s(state.items()[1]), index, flags[1]);
            value.set(lambda_item_adopt_scalar_home(js_make_number((double)index), &index_home));
            JS_RETURN_IF_ERROR(ops->set_last_index(state.items()[0], value.get()));
        }
    }
    return iterators->result(match.get(), false);
}

Item js_regexp_is_regexp_with_ops(Item value, bool* out, const JsRegExpOps* supplied) {
    const JsRegExpOps* ops = supplied ? supplied : &js_regexp_default_ops;
    *out = false;
    if (!ops->is_object(value)) return ItemNull;
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object(roots, value), match(roots, ItemNull);
    match.set(ops->get_key(object.get(), Item{.item = s2it(well_known_name_ref(JS_SYMBOL_MATCH))}));
    if (item_is_error(match.get())) return match.get();
    *out = get_type_id(match.get()) != LMD_TYPE_UNDEFINED ? ops->truthy(match.get()) : ops->native_is_regexp(object.get());
    return ItemNull;
}

template<JsStringIntrinsicOp operation>
Item js_regexp_string_query(Item receiver, Item regexp, const JsRegExpOps* supplied) {
    const JsRegExpOps* ops = supplied ? supplied : &js_regexp_default_ops;
    if (get_type_id(receiver) == LMD_TYPE_NULL || get_type_id(receiver) == LMD_TYPE_UNDEFINED)
        return ops->type_error("String method called on null or undefined");
    RootFrame roots(4);
    if (!roots.valid()) return ItemError;
    uint64_t receiver_home = 0, regexp_home = 0;
    Rooted<Item> source(roots, lambda_item_adopt_scalar_home(receiver, &receiver_home));
    Rooted<Item> matcher(roots, lambda_item_adopt_scalar_home(regexp, &regexp_home));
    Rooted<Item> method(roots, ItemNull), flags(roots, ItemNull);
    constexpr bool all = operation == JS_STRING_INTRINSIC_MATCH_ALL;
    constexpr auto symbol = all ? JS_SYMBOL_MATCH_ALL :
        operation == JS_STRING_INTRINSIC_MATCH ? JS_SYMBOL_MATCH : JS_SYMBOL_SEARCH;
    Item key = {.item = s2it(well_known_name_ref(symbol))};
    if (ops->is_object(matcher.get())) {
        bool is_regexp = false;
        if (all) JS_RETURN_IF_ERROR(js_regexp_is_regexp_with_ops(matcher.get(), &is_regexp, ops));
        if (is_regexp) {
            flags.set(ops->match_flags ? ops->match_flags(matcher.get()) : ops->get(matcher.get(), "flags"));
            if (item_is_error(flags.get())) return flags.get();
            if (get_type_id(flags.get()) == LMD_TYPE_NULL || get_type_id(flags.get()) == LMD_TYPE_UNDEFINED)
                return ops->type_error("String.prototype.matchAll requires global RegExp flags");
            flags.set(ops->to_string(flags.get()));
            if (item_is_error(flags.get())) return flags.get();
            if (!memchr(it2s(flags.get())->chars, 'g', it2s(flags.get())->len))
                return ops->type_error("String.prototype.matchAll requires a global RegExp");
        }
        method.set(ops->get_key(matcher.get(), key));
        if (item_is_error(method.get())) return method.get();
        if (get_type_id(method.get()) != LMD_TYPE_NULL && get_type_id(method.get()) != LMD_TYPE_UNDEFINED) {
            if (!ops->is_callable(method.get())) return ops->type_error("String protocol method is not callable");
            Item argument = source.get();
            return ops->call(method.get(), matcher.get(), &argument, 1);
        }
    }
    source.set(ops->to_string(source.get()));
    if (item_is_error(source.get())) return source.get();
    if (all) {
        flags.set(Item{.item = s2it(heap_create_name("g", 1))});
        if (!it2s(flags.get())) return ItemError;
    } else flags.set(make_js_undefined());
    matcher.set(ops->create(matcher.get(), flags.get()));
    if (item_is_error(matcher.get())) return matcher.get();
    method.set(ops->get_key(matcher.get(), key));
    if (item_is_error(method.get())) return method.get();
    if (!ops->is_callable(method.get())) return ops->type_error("RegExp protocol method is not callable");
    Item argument = source.get();
    return ops->call(method.get(), matcher.get(), &argument, 1);
}

template Item js_regexp_string_query<JS_STRING_INTRINSIC_MATCH>(Item, Item, const JsRegExpOps*);
template Item js_regexp_string_query<JS_STRING_INTRINSIC_MATCH_ALL>(Item, Item, const JsRegExpOps*);
template Item js_regexp_string_query<JS_STRING_INTRINSIC_SEARCH>(Item, Item, const JsRegExpOps*);

template<JsBuiltinId operation>
Item js_regexp_protocol_with_ops(Item receiver, Item* args, int argc, const JsRegExpOps* supplied) {
    const JsRegExpOps* ops = supplied ? supplied : &js_regexp_default_ops;
    if (operation == JS_BUILTIN_REGEXP_SYMBOL_REPLACE)
        return js_regexp_replace_with_ops(receiver, argc ? args[0] : make_js_undefined(),
            argc > 1 ? args[1] : make_js_undefined(), ops);
    if (operation == JS_BUILTIN_REGEXP_SYMBOL_SPLIT)
        return js_regexp_split_with_ops(receiver, argc ? args[0] : make_js_undefined(),
            argc > 1 ? args[1] : make_js_undefined(), ops);
    if (!ops->is_object(receiver)) return ops->type_error("RegExp method called on incompatible receiver");
    RootFrame roots(7);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object(roots, receiver), source(roots, argc ? args[0] : make_js_undefined());
    Rooted<Item> value(roots, ItemNull), result(roots, ItemNull), previous(roots, ItemNull);
    Rooted<Item> matches(roots, ItemNull), text(roots, ItemNull);
    if (operation == JS_BUILTIN_REGEXP_GET_FLAGS) {
        // generic flags reads each observable property in canonical dgimsuvy order.
        const struct { const char* name; char flag; } flags[] = {
            {"hasIndices", 'd'}, {"global", 'g'}, {"ignoreCase", 'i'}, {"multiline", 'm'},
            {"dotAll", 's'}, {"unicode", 'u'}, {"unicodeSets", 'v'}, {"sticky", 'y'}
        };
        char buffer[8]; int length = 0;
        for (const auto& flag : flags) {
            value.set(ops->get(object.get(), flag.name));
            if (item_is_error(value.get())) return value.get();
            if (ops->truthy(value.get())) buffer[length++] = flag.flag;
        }
        String* string = heap_strcpy(buffer, length);
        return string ? Item{.item = s2it(string)} : ItemError;
    }
    if (operation == JS_BUILTIN_REGEXP_TO_STRING) {
        source.set(ops->get(object.get(), "source"));
        if (item_is_error(source.get())) return source.get();
        source.set(ops->to_string(source.get()));
        if (item_is_error(source.get())) return source.get();
        value.set(ops->get(object.get(), "flags"));
        if (item_is_error(value.get())) return value.get();
        value.set(ops->to_string(value.get()));
        if (item_is_error(value.get())) return value.get();
        StrBuf* buffer = strbuf_new();
        if (!buffer) return ItemError;
        strbuf_append_char(buffer, '/');
        String* string = source.get().get_string(); strbuf_append_str_n(buffer, string->chars, string->len);
        strbuf_append_char(buffer, '/');
        string = value.get().get_string(); strbuf_append_str_n(buffer, string->chars, string->len);
        string = heap_strcpy(buffer->str, buffer->length); strbuf_free(buffer);
        return string ? Item{.item = s2it(string)} : ItemError;
    }
    if (operation == JS_BUILTIN_REGEXP_EXEC) return ops->builtin_exec(object.get(), source.get(), false);
    source.set(ops->to_string(source.get()));
    if (item_is_error(source.get())) return source.get();
    if (operation == JS_BUILTIN_REGEXP_TEST)
        return js_regexp_exec_with_ops(object.get(), source.get(), ops, true);
    if (operation == JS_BUILTIN_REGEXP_SYMBOL_SEARCH) {
        previous.set(ops->get(object.get(), "lastIndex"));
        if (item_is_error(previous.get())) return previous.get();
        // the previous value may borrow a mutable slot; retain its scalar before guest exec changes that slot.
        uint64_t previous_home = 0;
        previous.set(lambda_item_adopt_scalar_home(previous.get(), &previous_home));
        Item zero = {.item = i2it(0)};
        if (!ops->same_value(previous.get(), zero)) {
            value.set(ops->set_last_index(object.get(), zero));
            if (item_is_error(value.get())) return value.get();
        }
        result.set(js_regexp_exec_with_ops(object.get(), source.get(), ops, false));
        if (item_is_error(result.get())) return result.get();
        value.set(ops->get(object.get(), "lastIndex"));
        if (item_is_error(value.get())) return value.get();
        if (!ops->same_value(value.get(), previous.get())) {
            value.set(ops->set_last_index(object.get(), previous.get()));
            if (item_is_error(value.get())) return value.get();
        }
        // @@search returns Get(result, "index") unchanged; it performs no numeric conversion.
        return get_type_id(result.get()) == LMD_TYPE_NULL ? Item{.item = i2it(-1)} :
            js_retain_scalar(ops->get(result.get(), "index"));
    }
    if (ops->match_bulk) {
        bool admitted = false;
        result.set(ops->match_bulk(object.get(), source.get(), &admitted));
        if (admitted) return result.get();
    }
    // retained Test262 revisions observe flags first and global directly; keep their established order.
    value.set(ops->match_flags ? ops->match_flags(object.get()) : ops->get(object.get(), "flags"));
    if (item_is_error(value.get())) return value.get();
    value.set(ops->to_string(value.get()));
    if (item_is_error(value.get())) return value.get();
    value.set(ops->get(object.get(), "global"));
    if (item_is_error(value.get())) return value.get();
    if (!ops->truthy(value.get())) return js_regexp_exec_with_ops(object.get(), source.get(), ops, false);
    value.set(ops->get(object.get(), "unicode"));
    if (item_is_error(value.get())) return value.get();
    bool unicode = ops->truthy(value.get());
    value.set(ops->set_last_index(object.get(), Item{.item = i2it(0)}));
    if (item_is_error(value.get())) return value.get();
    matches.set(ops->array_new(0));
    if (item_is_error(matches.get())) return matches.get();
    bool any = false;
    for (;;) {
        result.set(js_regexp_exec_with_ops(object.get(), source.get(), ops, false));
        if (item_is_error(result.get())) return result.get();
        if (get_type_id(result.get()) == LMD_TYPE_NULL) return any ? matches.get() : ItemNull;
        text.set(ops->get(result.get(), "0"));
        if (item_is_error(text.get())) return text.get();
        text.set(ops->to_string(text.get()));
        if (item_is_error(text.get())) return text.get();
        value.set(ops->append(matches.get(), text.get()));
        if (item_is_error(value.get())) return value.get();
        any = true;
        if (!text.get().get_string()->len) {
            value.set(ops->get(object.get(), "lastIndex"));
            if (item_is_error(value.get())) return value.get();
            value.set(ops->to_number(value.get()));
            if (item_is_error(value.get())) return value.get();
            double number = it2d(value.get());
            int64_t index = isnan(number) || number <= 0 ? 0 : number >= 9007199254740991.0
                ? 9007199254740991LL : (int64_t)number;
            int64_t next = ops->advance ? ops->advance(object.get(), source.get().get_string(), index, unicode)
                : js_regex_advance_string_index_units(source.get().get_string(), index, unicode);
            value.set(push_d((double)next));
            value.set(ops->set_last_index(object.get(), value.get()));
            if (item_is_error(value.get())) return value.get();
        }
    }
}

#define JS_INSTANTIATE_PROTOCOL(op) \
    template Item js_regexp_protocol_with_ops<JS_BUILTIN_REGEXP_##op>(Item, Item*, int, const JsRegExpOps*);
JS_REGEXP_PROTOCOLS(JS_INSTANTIATE_PROTOCOL)
#undef JS_INSTANTIATE_PROTOCOL

// GetSubstitution with captures as Items (not RE2 StringPieces).
// Used by spec-compliant @@replace when exec may be overridden.
Item js_apply_replacement_from_items(StrBuf* buf, const char* repl, int repl_len,
    const char* src, int src_len, int64_t position,
    const char* matched_chars, int matched_len,
    Item* captures, int ncaptures, Item groups_obj, const JsRegExpOps* supplied, Item source, bool utf16)
{
    // literal substitutions neither read capture properties nor allocate temporary roots.
    if (!memchr(repl, '$', repl_len)) { strbuf_append_str_n(buf, repl, repl_len); return ItemNull; }
    const JsRegExpOps* ops = supplied ? supplied : &js_regexp_default_ops;
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> groups(roots, groups_obj), source_root(roots, source), value(roots, ItemNull);
    for (int i = 0; i < repl_len; i++) {
        if (repl[i] != '$' || i + 1 >= repl_len) {
            strbuf_append_char(buf, repl[i]);
            continue;
        }
        char next = repl[i + 1];
        if (next == '$') {
            strbuf_append_char(buf, '$'); i++;
        } else if (next == '&') {
            strbuf_append_str_n(buf, matched_chars, matched_len); i++;
        } else if (next == '`') {
            if (utf16) {
                value.set(js_str_substring_utf16(source_root.get(), 0, position));
                if (item_is_error(value.get())) return value.get();
                String* prefix = value.get().get_string(); strbuf_append_str_n(buf, prefix->chars, prefix->len);
            } else if (position > 0) strbuf_append_str_n(buf, src, position);
            i++;
        } else if (next == '\'') {
            int64_t after = position + (utf16 ? js_utf16_len(matched_chars, matched_len, false) : matched_len);
            if (utf16) {
                value.set(js_str_substring_utf16(source_root.get(), after, js_string_utf16_length(source_root.get().get_string())));
                if (item_is_error(value.get())) return value.get();
                String* tail = value.get().get_string(); strbuf_append_str_n(buf, tail->chars, tail->len);
            } else if (after < src_len) strbuf_append_str_n(buf, src + after, src_len - after);
            i++;
        } else if (next == '<') {
            // $<name> — named capture group reference (ES2018+)
            bool has_groups = !js_regexp_is_undefined(groups.get());
            if (!has_groups) { strbuf_append_char(buf, '$'); continue; }
            int name_start = i + 2, name_end = name_start;
            while (name_end < repl_len && repl[name_end] != '>') name_end++;
            if (name_end >= repl_len) { strbuf_append_char(buf, '$'); continue; }
            int name_len = name_end - name_start;
            value.set(js_name_item(repl + name_start, name_len));
            value.set(ops->get_key(groups.get(), value.get()));
            if (item_is_error(value.get())) return value.get();
            if (!js_regexp_is_undefined(value.get())) {
                value.set(ops->to_string(value.get()));
                if (item_is_error(value.get())) return value.get();
                String* vs = it2s(value.get());
                if (vs) strbuf_append_str_n(buf, vs->chars, vs->len);
            }
            i = name_end; // skip past '>'
        } else if (next >= '0' && next <= '9') {
            // $N or $NN capture group reference (ES spec §21.1.3.14.1 GetSubstitution)
            // Try two-digit first; if index > ncaptures, fall back to single digit (spec step f.vi).
            int first_digit = next - '0';
            bool has_second = (i + 2 < repl_len && repl[i + 2] >= '0' && repl[i + 2] <= '9');
            int group_idx = first_digit;
            bool used_two = false;
            if (has_second) {
                int two = first_digit * 10 + (repl[i + 2] - '0');
                if (two > 0 && two <= ncaptures) { group_idx = two; used_two = true; }
                // else: two > ncaptures or two == 0 → keep single digit (fallback per spec step f.vi)
            }
            if (group_idx > 0 && group_idx <= ncaptures) {
                Item cap = captures[group_idx - 1];
                if (get_type_id(cap) != LMD_TYPE_UNDEFINED) {
                    value.set(ops->to_string(cap));
                    if (item_is_error(value.get())) return value.get();
                    String* cs = it2s(value.get());
                    if (cs) strbuf_append_str_n(buf, cs->chars, cs->len);
                }
                // if cap is undefined, replace with empty string (no output)
                i++;
                if (used_two) i++;
            } else {
                // $0 alone, $00, or index > ncaptures (no valid group) → literal '$'
                strbuf_append_char(buf, '$');
                // don't consume the digit — it'll be output on next iteration
            }
        } else {
            strbuf_append_char(buf, '$');
        }
    }
    return ItemNull;
}

// The bulk path admits only facts whose ordinary Get/RegExpExec operations
// cannot call user code.  A raw own lookup proves the actual inherited exec
// capability without invoking a getter; every mutation/alternate receiver
// keeps the protocol loop below (S1.11, D7.2.2).
static bool js_regexp_builtin_bulk_eligible(Item regex, JsRegexData** out_rd) {
    if (out_rd) *out_rd = NULL;
    if (get_type_id(regex) != LMD_TYPE_MAP || !regex.map) return false;
    JsRegexData* rd = js_get_regex_data(regex);
    if (!rd || ((JsRegExpMapCarrier*)regex.map)->virtual_property_overrides != 0) {
        return false;
    }
    bool own_exec = false;
    js_map_shape_lookup_ext(regex.map, "exec", 4, &own_exec);
    if (own_exec) return false;
    RootFrame roots(2);
    Rooted<Item> regex_root(roots, regex);
    Rooted<Item> proto_root(roots, js_get_prototype(regex_root.get()));
    if (get_type_id(proto_root.get()) != LMD_TYPE_MAP || !proto_root.get().map) {
        return false;
    }
    bool found_exec = false;
    Item exec = js_map_shape_lookup_ext(proto_root.get().map, "exec", 4,
        &found_exec);
    Item builtin_exec = js_intrinsic_binding_get(
        JS_BUILTIN_OWNER_REGEXP_PROTOTYPE_METHOD, "exec", 4);
    if (!found_exec || exec.item != builtin_exec.item) return false;
    ShapeEntry* last_index = js_find_shape_entry(regex_root.get(), "lastIndex", 9);
    if (!last_index || jspd_is_accessor(last_index) ||
            !js_props_query_writable(regex_root.get().map, last_index,
                "lastIndex", 9)) {
        return false;
    }
    if (out_rd) *out_rd = js_get_regex_data(regex_root.get());
    return out_rd && *out_rd;
}

static Item js_try_builtin_regexp_match_bulk(Item regex, Item str,
        bool* out_admitted) {
    if (out_admitted) *out_admitted = false;
    JsRegexData* rd = NULL;
    if (!js_regexp_builtin_bulk_eligible(regex, &rd)) return ItemNull;
    if (!rd->global || rd->unicode || rd->needs_utf16_subject || rd->has_indices ||
            js_regex_num_groups(rd) != 1 || get_type_id(str) != LMD_TYPE_STRING) {
        return ItemNull;
    }
    RootFrame roots(3);
    Rooted<Item> regex_root(roots, regex);
    Rooted<Item> str_root(roots, str);
    Rooted<Item> results_root(roots, js_array_new(0));
    if (item_is_error(results_root.get())) return results_root.get();
    String* input = it2s(str_root.get());
    if (!input || !input->is_ascii) return ItemNull;
    if (out_admitted) *out_admitted = true;

    Item last_index_key = js_name_item("lastIndex", 9);
    Item set_status = js_regex_set_lastindex_strict(regex_root.get(),
        last_index_key, 0);
    if (item_is_error(set_status)) return set_status;
    JsRegexScratch<re2::StringPiece> matches_buf(1);
    if (matches_buf.count != 1 || !matches_buf.slots) return ItemError;
    int position = 0;
    int match_count = 0;
    int last_start = -1;
    int last_length = 0;
    for (int safety = 0; safety < 1000000 && position <= (int)input->len;
            safety++) {
        re2::RE2::Anchor anchor = rd->sticky ? re2::RE2::ANCHOR_START :
            re2::RE2::UNANCHORED;
        JsRegexMatchResult match = js_regex_match_internal(rd, input->chars,
            (int)input->len, position, anchor, matches_buf.slots, 1);
        if (match == JS_REGEX_MATCH_RESOURCE_ERROR) {
            js_regexp_update_last_match_span(input, last_start, last_length);
            return js_throw_range_error("RegExp match exceeded engine resources");
        }
        if (match != JS_REGEX_MATCH_FOUND) break;
        int start = (int)(matches_buf.slots[0].data() - input->chars);
        int match_len = (int)matches_buf.slots[0].size();
        int end = start + match_len;
        // The guarded bulk loop invokes no guest code; only its final legacy
        // match state is observable unless an operation below fails (S1.11).
        last_start = start;
        last_length = match_len;
        Item matched = js_str_substring_utf16(str_root.get(), start, end);
        if (item_is_error(matched)) {
            js_regexp_update_last_match_span(input, last_start, last_length);
            return matched;
        }
        Item pushed = js_array_push(results_root.get(), matched);
        if (item_is_error(pushed)) {
            js_regexp_update_last_match_span(input, last_start, last_length);
            return pushed;
        }
        match_count++;
        position = end + (match_len == 0 ? 1 : 0);
    }
    js_regexp_update_last_match_span(input, last_start, last_length);
    set_status = js_regex_set_lastindex_strict(regex_root.get(), last_index_key,
        0);
    if (item_is_error(set_status)) return set_status;
    return match_count == 0 ? ItemNull : results_root.get();
}

// no observable exec/callback runs here: retain only the final match and stream byte spans.
Item js_regexp_replace_spans(Item regex, Item str, Item replacement, void* matcher,
        const JsRegExpOps* values, const JsRegExpReplaceSpanOps* spans) {
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> regex_root(roots, regex), str_root(roots, str), replacement_root(roots, replacement);
    String* input = str_root.get().get_string();
    String* repl = replacement_root.get().get_string();
    // A replacement with no '$' has no capture/template substitutions. Test
    // once for the whole guarded builtin loop rather than parsing each match.
    bool literal_replacement = memchr(repl->chars, '$', repl->len) == NULL;

    Item set_status = values->set_last_index(regex_root.get(), Item{.item = i2it(0)});
    if (item_is_error(set_status)) return set_status;
    StrBuf* output = strbuf_new();
    if (!output) return ItemError;
    int position = 0;
    int copy_position = 0;
    bool found_match = false;
    int last_start = -1;
    int last_length = 0;
    while (position <= (int)input->len) {
        int start = 0, end = 0;
        int match = spans->match(matcher, input->chars, input->len, position, &start, &end);
        if (match < 0) {
            strbuf_free(output);
            Item recorded = spans->record(matcher, str_root.get(), last_start, last_start + last_length);
            return item_is_error(recorded) ? recorded : spans->failure(match);
        }
        if (!match) break;
        int match_len = end - start;
        if (start > copy_position) {
            strbuf_append_str_n(output, input->chars + copy_position,
                start - copy_position);
        }
        Item replacement_status = ItemNull;
        if (literal_replacement) {
            strbuf_append_str_n(output, repl->chars, (int)repl->len);
        } else {
            replacement_status = js_apply_replacement_from_items(output,
                repl->chars, (int)repl->len, input->chars, (int)input->len, start,
                input->chars + start, match_len, NULL, 0,
                make_js_undefined(), values, str_root.get(), false);
        }
        if (item_is_error(replacement_status)) {
            strbuf_free(output);
            Item recorded = spans->record(matcher, str_root.get(), start, end);
            return item_is_error(recorded) ? recorded : replacement_status;
        }
        last_start = start;
        last_length = match_len;
        found_match = true;
        copy_position = start + match_len;
        // matching never moves backward; an empty terminal match is processed once.
        // stop before adding one past the representable subject length.
        if (!match_len && copy_position == (int)input->len) break;
        position = copy_position + (match_len == 0 ? 1 : 0);
    }
    if (!found_match) {
        strbuf_free(output);
        set_status = values->set_last_index(regex_root.get(), Item{.item = i2it(0)});
        return item_is_error(set_status) ? set_status : str_root.get();
    }
    if (copy_position <= (int)input->len) {
        strbuf_append_str_n(output, input->chars + copy_position,
            (int)input->len - copy_position);
    }
    set_status = spans->record(matcher, str_root.get(), last_start, last_start + last_length);
    if (!item_is_error(set_status))
        set_status = values->set_last_index(regex_root.get(), Item{.item = i2it(0)});
    if (item_is_error(set_status)) {
        strbuf_free(output);
        return set_status;
    }
    return js_strbuf_take_item(output);
}

static Item js_try_builtin_regexp_replace_bulk(Item regex, Item str,
        Item replacement, bool* out_admitted) {
    if (out_admitted) *out_admitted = false;
    JsRegexData* rd = NULL;
    if (!js_regexp_builtin_bulk_eligible(regex, &rd) || !rd->global ||
            rd->unicode || rd->needs_utf16_subject || rd->has_indices ||
            js_regex_num_groups(rd) != 1 || get_type_id(str) != LMD_TYPE_STRING ||
            get_type_id(replacement) != LMD_TYPE_STRING) {
        return ItemNull;
    }
    RootFrame roots(3);
    Rooted<Item> regex_root(roots, regex);
    Rooted<Item> str_root(roots, str);
    Rooted<Item> replacement_root(roots, replacement);
    String* input = it2s(str_root.get());
    String* repl = it2s(replacement_root.get());
    if (!input || !repl) return ItemNull;
    // quantified built-in classes are nonempty and keep surrogate pairs in one run;
    // their byte spans support substitution without allocating UTF-16 match records.
    if (!input->is_ascii && (rd->simple_class.kind == JS_REGEX_SIMPLE_CLASS_NONE ||
            !rd->simple_class.one_or_more)) return ItemNull;
    if (out_admitted) *out_admitted = true;
    static const JsRegExpReplaceSpanOps spans = {
        [](void* opaque, const char* input, int length, int position, int* start, int* end) {
            auto* data = (JsRegexData*)opaque;
            re2::StringPiece match;
            int found = js_regex_match_internal(data, input, length, position,
                data->sticky ? re2::RE2::ANCHOR_START : re2::RE2::UNANCHORED, &match, 1);
            if (found > 0) { *start = match.data() - input; *end = *start + match.size(); }
            return found;
        },
        [](void*, Item input, int start, int end) {
            return js_regexp_update_last_match_spans(&js_regexp_last_match, input, &start, &end, 1, false);
        },
        [](int) { return js_throw_range_error("RegExp match exceeded engine resources"); }
    };
    return js_regexp_replace_spans(regex_root.get(), str_root.get(), replacement_root.get(),
        rd, &js_regexp_default_ops, &spans);
}

static Item js_regexp_replace_with_ops(Item receiver, Item source, Item replacement, const JsRegExpOps* ops) {
    RootFrame roots(9);
    if (!roots.valid()) return ItemError;
    uint64_t source_home = 0, replacement_home = 0, index_home = 0;
    Rooted<Item> regex(roots, receiver), string(roots, lambda_item_adopt_scalar_home(source, &source_home));
    Rooted<Item> replace(roots, lambda_item_adopt_scalar_home(replacement, &replacement_home));
    Rooted<Item> results(roots, ItemNull), result(roots, ItemNull), value(roots, ItemNull);
    Rooted<Item> matched(roots, ItemNull), groups(roots, ItemNull), piece(roots, ItemNull);
    if (!ops->is_object(regex.get())) return ops->type_error("RegExp replace receiver must be an object");
    string.set(ops->to_string(string.get()));
    if (item_is_error(string.get())) return string.get();
    bool functional = ops->is_callable(replace.get());
    if (!functional) {
        replace.set(ops->to_string(replace.get()));
        if (item_is_error(replace.get())) return replace.get();
    }
    if (ops->replace_bulk) {
        bool admitted = false;
        value.set(ops->replace_bulk(regex.get(), string.get(), replace.get(), &admitted));
        if (admitted) return value.get();
    }
    String* text = string.get().get_string();
    bool utf16 = !text->is_ascii;
    int64_t length = js_string_utf16_length(text);
    // retain the LJS corpus's observable flags/global policy, also used by @@match.
    if (!functional) {
        value.set(ops->match_flags ? ops->match_flags(regex.get()) : ops->get(regex.get(), "flags"));
        if (item_is_error(value.get())) return value.get();
        value.set(ops->to_string(value.get()));
        if (item_is_error(value.get())) return value.get();
    }
    value.set(ops->get(regex.get(), "global"));
    if (item_is_error(value.get())) return value.get();
    bool global = ops->truthy(value.get()), unicode = false;
    if (global) {
        value.set(ops->get(regex.get(), "unicode"));
        if (item_is_error(value.get())) return value.get();
        unicode = ops->truthy(value.get());
        value.set(ops->set_last_index(regex.get(), Item{.item = i2it(0)}));
        if (item_is_error(value.get())) return value.get();
    }
    // preserve the retained engine's specialized non-whitespace lane after its observable reads.
    if (ops == &js_regexp_default_ops && !utf16) {
        value.set(js_try_fast_replace_non_whitespace(regex.get(), string.get(), replace.get(),
            js_get_regex_data(regex.get()), functional));
        if (value.get().item != ItemNull.item || item_is_error(value.get())) return value.get();
    }
    results.set(ops->array_new(0));
    if (item_is_error(results.get())) return results.get();
    for (;;) {
        result.set(js_regexp_exec_with_ops(regex.get(), string.get(), ops, false));
        if (item_is_error(result.get())) return result.get();
        if (get_type_id(result.get()) == LMD_TYPE_NULL) break;
        value.set(ops->append(results.get(), result.get()));
        if (item_is_error(value.get())) return value.get();
        if (!global) break;
        value.set(ops->get(result.get(), "0"));
        if (item_is_error(value.get())) return value.get();
        value.set(ops->to_string(value.get()));
        if (item_is_error(value.get())) return value.get();
        if (!value.get().get_string()->len) {
            value.set(ops->get(regex.get(), "lastIndex"));
            if (item_is_error(value.get())) return value.get();
            value.set(ops->to_number(value.get()));
            if (item_is_error(value.get())) return value.get();
            int64_t index;
            JS_RETURN_IF_ERROR(js_array_to_length_status(value.get(), &index));
            // positions produced by generic exec records are always UTF-16 indices.
            // JS permits 2^53 here; Lambda's compact-int boxing intentionally saturates at INT53_MAX.
            value.set(lambda_item_adopt_scalar_home(js_make_number((double)
                js_regex_advance_string_index_units(text, index, unicode)), &index_home));
            value.set(ops->set_last_index(regex.get(), value.get()));
            if (item_is_error(value.get())) return value.get();
        }
    }
    StrBuf* output = strbuf_new();
    if (!output) return ItemError;
    // one exit path releases the native buffer on getter/callback failure.
    auto build = [&]() -> Item {
        int64_t next = 0;
        for (int64_t ri = 0; ri < results.get().array->length; ri++) {
            result.set(results.get().array->items[ri]);
            value.set(ops->get(result.get(), "length"));
            if (item_is_error(value.get())) return value.get();
            value.set(ops->to_number(value.get()));
            if (item_is_error(value.get())) return value.get();
            int64_t extent;
            JS_RETURN_IF_ERROR(js_array_to_length_status(value.get(), &extent));
            int64_t captures_count = extent ? extent - 1 : 0;
            matched.set(ops->get(result.get(), "0"));
            if (item_is_error(matched.get())) return matched.get();
            matched.set(ops->to_string(matched.get()));
            if (item_is_error(matched.get())) return matched.get();
            value.set(ops->get(result.get(), "index"));
            if (item_is_error(value.get())) return value.get();
            value.set(ops->to_number(value.get()));
            if (item_is_error(value.get())) return value.get();
            int64_t position;
            JS_RETURN_IF_ERROR(js_array_to_length_status(value.get(), &position));
            if (position > length) position = length;
            // the call ABI uses int argc; larger requests cannot be represented or allocated.
            if (captures_count > INT_MAX - 4) return ItemError;
            int count = (int)captures_count;
            RootSpan arguments((size_t)count + 4);
            if (!arguments.valid()) return ItemError;
            Item* argv = arguments.items();
            argv[0] = matched.get();
            for (int i = 0; i < count; i++) {
                char key[24]; snprintf(key, sizeof(key), "%d", i + 1);
                value.set(ops->get(result.get(), key));
                if (item_is_error(value.get())) return value.get();
                // null is a present capture and ToString(null) is observable.
                if (get_type_id(value.get()) != LMD_TYPE_UNDEFINED) value.set(ops->to_string(value.get()));
                if (item_is_error(value.get())) return value.get();
                argv[i + 1] = value.get();
            }
            groups.set(ops->get(result.get(), "groups"));
            if (item_is_error(groups.get())) return groups.get();
            bool has_groups = get_type_id(groups.get()) != LMD_TYPE_UNDEFINED;
            if (functional) {
                argv[count + 1] = Item{.item = i2it(position)};
                argv[count + 2] = string.get();
                // arbitrary scalar groups may borrow a mutable record slot across the call.
                uint64_t groups_home = 0;
                argv[count + 3] = lambda_item_adopt_scalar_home(groups.get(), &groups_home);
                value.set(ops->call(replace.get(), make_js_undefined(), argv, count + (has_groups ? 4 : 3)));
                if (item_is_error(value.get())) return value.get();
                value.set(ops->to_string(value.get()));
                if (item_is_error(value.get())) return value.get();
            } else {
                if (has_groups) {
                    // the retained generic ToObject helper accepts null for legacy callers; this protocol must reject it.
                    if (get_type_id(groups.get()) == LMD_TYPE_NULL) return ops->type_error("RegExp replace groups cannot be null");
                    groups.set(ops->to_object(groups.get()));
                    if (item_is_error(groups.get())) return groups.get();
                }
                StrBuf* substituted = strbuf_new();
                if (!substituted) return ItemError;
                String* replacement_text = replace.get().get_string();
                String* match_text = matched.get().get_string();
                Item status = js_apply_replacement_from_items(substituted,
                    replacement_text->chars, replacement_text->len, text->chars, text->len, position,
                    match_text->chars, match_text->len, argv + 1, count, groups.get(), ops, string.get(), utf16);
                if (!item_is_error(status)) status = js_strbuf_take_item(substituted);
                else strbuf_free(substituted);
                value.set(status);
                if (item_is_error(value.get())) return value.get();
            }
            if (position >= next) {
                piece.set(js_str_substring_utf16(string.get(), next, position));
                if (item_is_error(piece.get())) return piece.get();
                String* prefix = piece.get().get_string();
                strbuf_append_str_n(output, prefix->chars, prefix->len);
                String* replacement_text = value.get().get_string();
                strbuf_append_str_n(output, replacement_text->chars, replacement_text->len);
                next = position + js_string_utf16_length(matched.get().get_string());
            }
        }
        if (next < length) {
            piece.set(js_str_substring_utf16(string.get(), next, length));
            if (item_is_error(piece.get())) return piece.get();
            String* tail = piece.get().get_string(); strbuf_append_str_n(output, tail->chars, tail->len);
        }
        return ItemNull;
    };
    Item status = build();
    if (item_is_error(status)) { strbuf_free(output); return status; }
    return js_strbuf_take_item(output);
}

// RegExp.prototype[@@split](string, limit) — ES spec §22.2.5.13
// True when a UTF-16 code-unit index names the *trailing* half of an astral
// character. The subject stays UTF-8, where that boundary lives inside a single
// 4-byte sequence and therefore has no byte offset — `exec` cannot be seated
// there at all. In a well-formed UTF-8 subject a low surrogate code unit only
// ever arises as the second half of such a pair, so this is exact.
static bool js_split_index_is_trailing_surrogate(String* s, int64_t index) {
    if (!s || s->is_ascii || index <= 0) return false;
    int unit = js_string_utf16_code_unit_at(s, index);
    return utf_is_low_surrogate((uint32_t)unit);
}

static Item js_regexp_split_with_ops(Item this_val, Item str, Item limit, const JsRegExpOps* ops) {
    // @@split creates its splitter and result before its first RegExpExec.
    // Keep every cross-safepoint value rooted so a collection cannot finalize
    // the split matcher while this native frame still borrows it (D6.3.3).
    RootFrame roots(11);
    uint64_t source_home = 0, limit_home = 0;
    Rooted<Item> receiver_root(roots, this_val);
    Rooted<Item> string_root(roots, lambda_item_adopt_scalar_home(str, &source_home));
    Rooted<Item> constructor_root(roots, make_js_undefined());
    Rooted<Item> flags_root(roots, make_js_undefined());
    Rooted<Item> new_flags_root(roots, make_js_undefined());
    Rooted<Item> splitter_root(roots, make_js_undefined());
    Rooted<Item> result_root(roots, make_js_undefined());
    Rooted<Item> match_root(roots, ItemNull);
    Rooted<Item> last_match_root(roots, ItemNull);
    Rooted<Item> value_root(roots, make_js_undefined());
    Rooted<Item> limit_root(roots, lambda_item_adopt_scalar_home(limit, &limit_home));
    if (!roots.valid()) return ItemError;

    // Step 2: Type(rx) must be Object
    if (!ops->is_object(receiver_root.get())) {
        return ops->type_error("RegExp.prototype[@@split] called on incompatible receiver");
    }
    // Step 3: S = ToString(string)
    if (get_type_id(string_root.get()) != LMD_TYPE_STRING) {
        str = ops->to_string(string_root.get());
        string_root.set(str);
    } else {
        str = string_root.get();
    }
    if (item_is_error(str)) return str;
    String* s_str = it2s(str);
    int byte_size = s_str ? (int)s_str->len : 0;

    constructor_root.set(js_regexp_species_constructor(receiver_root.get(), ops));
    if (item_is_error(constructor_root.get())) return constructor_root.get();

    // Step 5-6: flags = ToString(Get(rx, "flags")); unicodeMatching = (flags includes 'u')
    JS_ASSIGN_OR_RETURN(flags_val, ops->get(receiver_root.get(), "flags"));
    value_root.set(flags_val);
    JS_ASSIGN_OR_RETURN(flags_str_item, (get_type_id(value_root.get()) == LMD_TYPE_STRING)
        ? value_root.get() : ops->to_string(value_root.get()));
    flags_root.set(flags_str_item);
    String* flags_str = (get_type_id(flags_str_item) == LMD_TYPE_STRING) ? it2s(flags_str_item) : NULL;
    const char* fl = flags_str ? flags_str->chars : "";
    int fl_len = flags_str ? (int)flags_str->len : 0;
    bool unicode_matching = false;
    bool has_y = false;
    for (int i = 0; i < fl_len; i++) {
        if (fl[i] == 'u' || fl[i] == 'v') unicode_matching = true;
        if (fl[i] == 'y') has_y = true;
    }
    // RegExpExec reports match positions and writes lastIndex in UTF-16 code
    // units whatever the flags say, so @@split's own cursors must count the
    // same unit. Sizing and slicing this loop in UTF-8 bytes only agreed with
    // `e` for ASCII subjects; on any wider character the two drifted apart and
    // the loop both sliced mid-character and compared incommensurable offsets.
    // `unicode_matching` still selects surrogate-pair handling in
    // AdvanceStringIndex below — that, and not the index unit, is what `u`
    // governs here.
    int64_t size = (s_str
        ? js_string_utf16_length(s_str)
        : 0);
    (void)byte_size;
    // Step 7: newFlags = has_y ? flags : flags + "y"
    Item new_flags_item;
    if (has_y) {
        new_flags_item = flags_root.get();
    } else {
        StrBuf* buffer = strbuf_new();
        if (!buffer) return ItemError;
        strbuf_append_str_n(buffer, fl, fl_len); strbuf_append_char(buffer, 'y');
        new_flags_item = js_strbuf_take_item(buffer);
        if (item_is_error(new_flags_item)) return new_flags_item;
    }
    new_flags_root.set(new_flags_item);

    // Step 8: splitter = Construct(C, « rx, newFlags »)
    Item ctor_args[2] = { receiver_root.get(), new_flags_root.get() };
    JS_ASSIGN_OR_RETURN(splitter, ops->construct(constructor_root.get(), ctor_args, 2));
    splitter_root.set(splitter);

    // Step 9-10: A = ArrayCreate(0); lengthA = 0
    Item A = ops->array_new(0);
    result_root.set(A);
    if (item_is_error(A)) return A;
    uint32_t lengthA = 0;

    // Step 11: lim = (limit undefined) ? 2^32-1 : ToUint32(limit)
    uint32_t lim;
    if (get_type_id(limit_root.get()) == LMD_TYPE_UNDEFINED) {
        lim = 0xFFFFFFFFu;
    } else {
        JS_ASSIGN_OR_RETURN(ln, ops->to_number(limit_root.get()));
        double dl = js_get_number(ln);
        if (isnan(dl) || dl == 0.0) lim = 0;
        else if (isinf(dl)) lim = 0;
        else {
            double r = fmod(trunc(dl), 4294967296.0);
            if (r < 0) r += 4294967296.0;
            lim = (uint32_t)r;
        }
    }
    // Step 12: If lim == 0, return A.
    if (lim == 0) return result_root.get();

    // Step 13: If size == 0:
    if (size == 0) {
        // a. z = ? RegExpExec(splitter, S)
        JS_ASSIGN_OR_RETURN(z, js_regexp_exec_with_ops(splitter_root.get(), string_root.get(), ops, false));
        match_root.set(z);
        // b. If z is not null, return A
        if (get_type_id(match_root.get()) != LMD_TYPE_NULL &&
                match_root.get().item != ItemNull.item) return result_root.get();
        // c. Append S to A; return A
        JS_RETURN_IF_ERROR(ops->append(result_root.get(), string_root.get()));
        return result_root.get();
    }

    // Step 14-onwards: q = p = 0; loop
    int64_t p = 0, q = 0;
    // Without `u`, AdvanceStringIndex steps one code unit, so `q` can land
    // between an astral character's surrogate halves — a position this UTF-8
    // subject cannot express as a byte offset. Only a zero-width match is
    // possible there: a pattern needing surrogate granularity would already
    // have had its subject expanded (needs_utf16_subject), and anything
    // consuming input cannot start inside a character. So carry the splitter's
    // zero-width answer from the last position we *could* seat it and apply it
    // to the one we cannot, instead of asking exec for an impossible offset.
    bool subject_is_utf8 = !unicode_matching && ops->split_utf8_native &&
        ops->split_utf8_native(splitter_root.get());
    JsRegexData* scan_data = NULL;
    // D7.4.1: a builtin splitter has no observable failed exec probes.
    // find its next seat once, then keep the ordinary match/capture protocol.
    bool skip_failed_probes = ops == &js_regexp_default_ops && s_str &&
        !unicode_matching && js_regexp_builtin_bulk_eligible(splitter_root.get(), &scan_data) &&
        !scan_data->needs_utf16_subject && !scan_data->bt && !scan_data->special_property_kind &&
        js_regex_num_groups(scan_data) == 1 &&
        // lone UTF-16 surrogates have no seat in a direct UTF-8 search.
        (s_str->is_ascii || utf8_valid(s_str->chars, s_str->len));
    bool zero_width_at_last_seat = false;
    // The last successful match object, replayed for its captures when the
    // synthesized branch below stands in for an unseatable position.
    while (q < size) {
        if (skip_failed_probes && !js_split_index_is_trailing_surrogate(it2s(string_root.get()), q)) {
            String* input = it2s(string_root.get());
            re2::StringPiece seat;
            JsRegexMatchResult found = js_regex_match_internal(scan_data,
                input->chars, (int)input->len, js_utf16_idx_to_byte(input, q),
                re2::RE2::UNANCHORED, &seat, 1);
            if (found == JS_REGEX_MATCH_RESOURCE_ERROR)
                return js_throw_range_error("RegExp match exceeded engine resources");
            int64_t next = found == JS_REGEX_MATCH_FOUND ? js_utf16_index_from_byte(input,
                (int)(seat.data() - input->chars)) : size;
            if (next >= size) {
                // the skipped sticky failures leave lastIndex at zero; a
                // match at the terminal boundary is never visited by @@split.
                JS_RETURN_IF_ERROR(ops->set_last_index(splitter_root.get(), (Item){.item = i2it(0)}));
                break;
            }
            q = next;
        }
        Item z = ItemNull;
        match_root.set(z);
        bool synthesized = subject_is_utf8 &&
            js_split_index_is_trailing_surrogate(s_str, q);
        if (synthesized) {
            if (!zero_width_at_last_seat) {
                q = js_regex_advance_string_index_units(s_str, q, unicode_matching);
                continue;
            }
            // Stand in for exec: a zero-width match at q, carrying the last
            // match object so the capture replay below stays identical.
            z = last_match_root.get();
            match_root.set(z);
        } else {
            // a. ? Set(splitter, "lastIndex", q, true)
            JS_ASSIGN_OR_RETURN(set_result, ops->set_last_index(splitter_root.get(), Item{.item = i2it(q)}));
            // b. z = ? RegExpExec(splitter, S)
            JS_ASSIGN_OR_RETURN_INTO(z, js_regexp_exec_with_ops(
                splitter_root.get(), string_root.get(), ops, false));
            match_root.set(z);
        }
        // c. If z is null, q = AdvanceStringIndex(S, q, unicode)
        if (get_type_id(match_root.get()) == LMD_TYPE_NULL ||
                match_root.get().item == ItemNull.item) {
            zero_width_at_last_seat = false;
            q = js_regex_advance_string_index_units(s_str, q, unicode_matching);
        } else {
            // d. e = ? ToLength(? Get(splitter, "lastIndex"))
            int64_t e_int;
            if (synthesized) {
                e_int = q;  // zero-width by construction; lastIndex is stale here
            } else {
                JS_ASSIGN_OR_RETURN(li_val, ops->get(splitter_root.get(), "lastIndex"));
                JS_ASSIGN_OR_RETURN_INTO(li_val, ops->to_number(li_val));
                double dle = js_get_number(li_val);
                if (isnan(dle) || dle <= 0) e_int = 0;
                else if (dle > 9007199254740991.0) e_int = (int64_t)9007199254740991LL;
                else e_int = (int64_t)dle;
            }
            // e. e = min(e, size)
            int64_t e = e_int > size ? size : e_int;
            if (!synthesized) {
                // the splitter is sticky, so a match begins at q; e == q means
                // it matched zero-width right here.
                zero_width_at_last_seat = (e == q);
                last_match_root.set(match_root.get());
            }
            // f. If e == p, q = AdvanceStringIndex(S, q, unicode)
            if (e == p) {
                q = js_regex_advance_string_index_units(s_str, q, unicode_matching);
            } else {
                // i. T = substring(S, p, q)
                int64_t t_len = q - p;
                Item T = (t_len > 0) ? js_str_substring_utf16(string_root.get(), p, q)
                                     : ItemEmptyString;
                value_root.set(T);
                // ii. Append T to A; lengthA++; if lengthA == lim, return A
                if (item_is_error(value_root.get())) return value_root.get();
                JS_RETURN_IF_ERROR(ops->append(result_root.get(), value_root.get())); lengthA++;
                if ((uint32_t)lengthA == lim) return result_root.get();
                // iii. p = e
                p = e;
                // iv. nCaptures = max(LengthOfArrayLike(z) - 1, 0)
                JS_ASSIGN_OR_RETURN(zl_val, ops->get(match_root.get(), "length"));
                JS_ASSIGN_OR_RETURN(zl_num, ops->to_number(zl_val));
                double zlen_d = js_get_number(zl_num);
                int64_t zlen_i;
                if (isnan(zlen_d) || zlen_d <= 0) zlen_i = 0;
                else if (zlen_d > 9007199254740991.0) zlen_i = (int64_t)9007199254740991LL;
                else zlen_i = (int64_t)zlen_d;
                int64_t nCaptures = zlen_i > 0 ? zlen_i - 1 : 0;
                // v. For i = 1..nCaptures: append Get(z, i)
                for (int64_t ci = 1; ci <= nCaptures; ci++) {
                    char idx_buf[24];
                    snprintf(idx_buf, sizeof(idx_buf), "%lld", (long long)ci);
                    JS_ASSIGN_OR_RETURN(nextCap, ops->get(match_root.get(), idx_buf));
                    value_root.set(nextCap);
                    if (item_is_error(value_root.get())) return value_root.get();
                    JS_RETURN_IF_ERROR(ops->append(result_root.get(), value_root.get())); lengthA++;
                    if ((uint32_t)lengthA == lim) return result_root.get();
                }
                // vi. q = p
                q = p;
            }
        }
    }
    // Step 17-18: T = substring(S, p, size); append T
    int64_t t_len = size - p;
    Item T = (t_len > 0) ? js_str_substring_utf16(string_root.get(), p, size)
                         : ItemEmptyString;
    value_root.set(T);
    if (item_is_error(value_root.get())) return value_root.get();
    JS_RETURN_IF_ERROR(ops->append(result_root.get(), value_root.get()));
    return result_root.get();
}

// =============================================================================
// String replace/replaceAll implementation with regex + callback support
// =============================================================================

// v46: Process $-substitution patterns in replacement strings per ES spec
// $$ → $, $& → matched, $` → before match, $' → after match, $N → capture group N
// $<name> → named capture group (ES2018 §21.1.3.17.1 step 11)
static void js_apply_replacement(StrBuf* buf, const char* repl, int repl_len,
    const char* src, int src_len, int match_start, int match_len,
    re2::StringPiece* groups, int ngroups, Item groups_obj)
{
    for (int i = 0; i < repl_len; i++) {
        if (repl[i] == '$' && i + 1 < repl_len) {
            char next = repl[i + 1];
            if (next == '$') {
                strbuf_append_char(buf, '$');
                i++;
            } else if (next == '&') {
                strbuf_append_str_n(buf, src + match_start, match_len);
                i++;
            } else if (next == '`') {
                strbuf_append_str_n(buf, src, match_start);
                i++;
            } else if (next == '\'') {
                int after = match_start + match_len;
                if (after < src_len)
                    strbuf_append_str_n(buf, src + after, src_len - after);
                i++;
            } else if (next == '<') {
                // $<name> — named capture group reference (ES2018)
                if (groups_obj.item == ItemNull.item || groups_obj.item == make_js_undefined().item) {
                    strbuf_append_char(buf, '$');
                } else {
                    int name_start = i + 2;
                    int name_end = name_start;
                    while (name_end < repl_len && repl[name_end] != '>') name_end++;
                    if (name_end >= repl_len) {
                        // no closing '>' — emit literal $<
                        strbuf_append_char(buf, '$');
                    } else {
                        int name_len = name_end - name_start;
                        Item val = js_get_name_key(groups_obj, repl + name_start, name_len);
                        if (val.item != make_js_undefined().item && val.item != ItemNull.item) {
                            Item val_str = js_to_string(val);
                            String* vs = it2s(val_str);
                            if (vs) strbuf_append_str_n(buf, vs->chars, vs->len);
                        }
                        // else: undefined group → replace with empty string
                        i = name_end; // skip past '>'
                    }
                }
            } else if (next >= '0' && next <= '9') {
                // $N or $NN capture group reference (ES spec §21.1.3.14.1 GetSubstitution)
                // Handles $1-$9, $01-$09, $10-$99
                int first_digit = next - '0';
                bool has_second_digit = (i + 2 < repl_len && repl[i + 2] >= '0' && repl[i + 2] <= '9');
                int group_idx = first_digit;
                bool used_two_digits = false;
                if (has_second_digit) {
                    int two_digit = first_digit * 10 + (repl[i + 2] - '0');
                    if (two_digit > 0 && two_digit < ngroups) {
                        group_idx = two_digit;
                        used_two_digits = true;
                    }
                }
                // $0 alone or $00 or $0N with no valid group → literal $
                if (group_idx <= 0 || group_idx >= ngroups || !groups) {
                    strbuf_append_char(buf, '$');
                    // don't consume the digit — it'll be output normally next iteration
                } else {
                    if (groups[group_idx].data()) {
                        strbuf_append_str_n(buf, groups[group_idx].data(), (int)groups[group_idx].size());
                    }
                    // else: capture is undefined, replace with empty string
                    i++; // consume the digit
                    if (used_two_digits) i++; // consume second digit
                }
            } else {
                strbuf_append_char(buf, '$');
            }
        } else {
            strbuf_append_char(buf, repl[i]);
        }
    }
}

// build a named groups object from regex match data (for replace $<name> and callback)
static Item js_build_groups_object(JsRegexData* rd, re2::StringPiece* matches, int num_groups) {
    if (rd && rd->simple_class.kind != JS_REGEX_SIMPLE_CLASS_NONE) {
        return make_js_undefined();
    }
    if (rd->bt) {
        int nc = js_bt_named_count(rd->bt);
        if (nc <= 0) return make_js_undefined();
        Item groups_obj = js_object_create(ItemNull);
        for (int gi = 0; gi < nc; gi++) {
            int nl = 0; const char* nm = js_bt_named_name(rd->bt, gi, &nl);
            int idx = js_bt_named_index(rd->bt, gi);
            Item val = make_js_undefined();
            if (idx >= 0 && idx < num_groups && matches[idx].data()) {
                int mlen = (int)matches[idx].size();
                val = (Item){.item = s2it(heap_strcpy((char*)matches[idx].data(), mlen))};
            }
            js_set_name_key(groups_obj, nm, nl, val);
        }
        return groups_obj;
    }
    const std::map<std::string, int>& named = rd->re2->NamedCapturingGroups();
    if (named.empty()) return make_js_undefined();
    Item groups_obj = js_object_create(ItemNull);
    for (auto& pair : named) {
        int re2_idx = pair.second;
        int idx = re2_idx;
                Item val = make_js_undefined();
        if (idx < num_groups && matches[idx].data()) {
            int mlen = (int)matches[idx].size();
            val = (Item){.item = s2it(heap_strcpy((char*)matches[idx].data(), mlen))};
        }
        int js_name_len = (int)pair.first.size();
        const char* js_name = js_regex_original_group_name(rd, pair.first.c_str(),
            (int)pair.first.size(), &js_name_len);
        js_set_name_key(groups_obj, js_name, js_name_len, val);
    }
    return groups_obj;
}

static int js_utf8_decode_one_bmp(const char* s, int len, int pos, int* codepoint) {
    if (pos >= len) return 0;
    unsigned char c0 = (unsigned char)s[pos];
    if (c0 < 0x80) {
        *codepoint = c0;
        return 1;
    }
    if ((c0 & 0xE0) == 0xC0 && pos + 1 < len) {
        unsigned char c1 = (unsigned char)s[pos + 1];
        if ((c1 & 0xC0) == 0x80) {
            *codepoint = ((c0 & 0x1F) << 6) | (c1 & 0x3F);
            return 2;
        }
    }
    if ((c0 & 0xF0) == 0xE0 && pos + 2 < len) {
        unsigned char c1 = (unsigned char)s[pos + 1];
        unsigned char c2 = (unsigned char)s[pos + 2];
        if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80) {
            *codepoint = ((c0 & 0x0F) << 12) | ((c1 & 0x3F) << 6) | (c2 & 0x3F);
            return 3;
        }
    }
    *codepoint = c0;
    return 1;
}

extern "C" int64_t js_string_last_fromCharCode_cp(Item str_item);

static bool js_replacement_has_dollar_pattern(String* repl) {
    if (!repl) return false;
    for (int i = 0; i < (int)repl->len; i++) {
        if (repl->chars[i] == '$') return true;
    }
    return false;
}

static Item js_replace_nonws_runs(Item str, String* s, String* repl) {
    if (!s || !repl) return str;
    int64_t cached_cp = js_string_last_fromCharCode_cp(str);
    if (cached_cp >= 0) {
        return js_is_whitespace_cp((int)cached_cp) ? str :
            (Item){.item = s2it(repl)};
    }
    int single_cp = 0;
    int single_width = js_utf8_decode_one_bmp(s->chars, (int)s->len, 0, &single_cp);
    if (single_width == (int)s->len && single_width > 0) {
        return js_is_whitespace_cp(single_cp) ? str :
            (Item){.item = s2it(repl)};
    }
    StrBuf* buf = strbuf_new();
    bool changed = false;
    int pos = 0;
    int last = 0;
    while (pos < (int)s->len) {
        int cp = 0;
        int width = js_utf8_decode_one_bmp(s->chars, (int)s->len, pos, &cp);
        if (width <= 0) break;
        if (js_is_whitespace_cp(cp)) {
            pos += width;
            continue;
        }
        int start = pos;
        pos += width;
        while (pos < (int)s->len) {
            int next_cp = 0;
            int next_width = js_utf8_decode_one_bmp(s->chars, (int)s->len, pos, &next_cp);
            if (next_width <= 0 || js_is_whitespace_cp(next_cp)) break;
            pos += next_width;
        }
        if (start > last) strbuf_append_str_n(buf, s->chars + last, start - last);
        if (repl->len > 0) strbuf_append_str_n(buf, repl->chars, repl->len);
        last = pos;
        changed = true;
    }
    if (!changed) {
        strbuf_free(buf);
        return str;
    }
    if (last < (int)s->len) strbuf_append_str_n(buf, s->chars + last, (int)s->len - last);
    return js_strbuf_take_item(buf);
}

static Item js_try_fast_replace_non_whitespace(Item regex, Item str, Item replacement,
                                               JsRegexData* rd, bool replacement_is_func) {
    if (!rd || !rd->global || replacement_is_func) return ItemNull;
    bool own_source = false;
    Item source_item = js_map_shape_lookup_ext(regex.map, "source", 6, &own_source);
    const char* source_chars = NULL;
    int source_len = 0;
    if (own_source && get_type_id(source_item) == LMD_TYPE_STRING) {
        String* source = it2s(source_item);
        source_chars = source ? source->chars : NULL;
        source_len = source ? (int)source->len : 0;
    }
    if (!source_chars || source_len != 3 || memcmp(source_chars, "\\S+", 3) != 0) return ItemNull;
    JS_ASSIGN_OR_RETURN(repl_item, js_to_string(replacement));
    String* repl = it2s(repl_item);
    if (!repl || js_replacement_has_dollar_pattern(repl)) return ItemNull;

    String* s = it2s(str);
    if (!s) return str;
    return js_replace_nonws_runs(str, s, repl);
}



// MIR only calls this for literal replacements that were scanned at compile
// time and contain no '$' patterns. Keeping that fact in the callee avoids
// rechecking the same literal inside tight test262 scans.

// memmem-shaped wrapper over lib's candidate-scan kernel (str_find): macOS
// memmem is a scalar first-byte loop, 4.7x slower here, and the Windows
// fallback in windows_compat.h compares at every position
static inline const char* js_str_search(const char* hay, size_t hay_len,
                                        const char* needle, size_t needle_len) {
    size_t at = str_find(hay, hay_len, needle, needle_len);
    return at == STR_NPOS ? NULL : hay + at;
}

Item js_string_replace_impl(Item str, Item* args, int argc, bool is_replace_all) {
    String* s = it2s(str);
    if (!s) return str;
    Item search_arg = (argc >= 1) ? args[0] : make_js_undefined();
    Item replacement_arg = (argc >= 2) ? args[1] : make_js_undefined();
    bool replacement_is_func = js_is_callable(replacement_arg);
    JsRegexData* rd = js_get_regex_data(search_arg);

    if (rd) {
        if (!replacement_is_func) {
            JS_ASSIGN_OR_RETURN_INTO(replacement_arg, js_to_string(replacement_arg));
        }
        if (s->len == 0 && !is_replace_all) return str;
        Item fast = js_try_fast_replace_non_whitespace(search_arg, str, replacement_arg, rd, replacement_is_func);
        if (fast.item != ItemNull.item || item_is_error(fast)) return fast;
        // regex-based replace
        re2::StringPiece input(s->chars, s->len);
        int ngroups = js_regex_num_groups(rd);
        JsRegexScratch<re2::StringPiece> matches_buf(ngroups);
        ngroups = matches_buf.count;
        re2::StringPiece* matches = matches_buf.slots;
        StrBuf* buf = strbuf_new();
        int pos = 0;
        bool found_match = false;
        while (pos <= (int)s->len) {
            JsRegexMatchResult match_result = js_regex_match_internal(
                rd, s->chars, (int)s->len, pos, re2::RE2::UNANCHORED, matches, ngroups);
            if (match_result == JS_REGEX_MATCH_RESOURCE_ERROR) {
                strbuf_free(buf);
                return js_throw_range_error("RegExp match exceeded engine resources");
            }
            if (match_result != JS_REGEX_MATCH_FOUND) break;
            found_match = true;
            int match_start = (int)(matches[0].data() - s->chars);
            int match_len = (int)matches[0].size();
            // append text before match
            if (match_start > pos)
                strbuf_append_str_n(buf, s->chars + pos, match_start - pos);
            if (replacement_is_func) {
                // call function(match, g1, g2, ..., offset, originalString, groups)
                Item groups_obj = js_build_groups_object(rd, matches, ngroups);
                bool has_groups = (groups_obj.item != make_js_undefined().item);
                int fn_argc = ngroups + 2 + (has_groups ? 1 : 0);
                Item* fn_args = LAMBDA_ALLOCA(fn_argc, Item);
                for (int i = 0; i < ngroups; i++) {
                    if (matches[i].data()) {
                        fn_args[i] = (Item){.item = s2it(heap_strcpy(
                            (char*)matches[i].data(), (int)matches[i].size()))};
                    } else {
                        fn_args[i] = make_js_undefined();
                    }
                }
                fn_args[ngroups] = (Item){.item = i2it(match_start)};
                fn_args[ngroups + 1] = str;
                if (has_groups) fn_args[ngroups + 2] = groups_obj;
                Item result = js_call_function(replacement_arg, make_js_undefined(), fn_args, fn_argc);
                if (item_is_error(result)) { strbuf_free(buf); return result; }
                Item result_str = js_to_string(result);
                if (item_is_error(result_str)) { strbuf_free(buf); return result_str; }
                String* rs = it2s(result_str);
                if (rs) strbuf_append_str_n(buf, rs->chars, rs->len);
            } else {
                // string replacement with $-substitution patterns
                Item groups_obj = js_build_groups_object(rd, matches, ngroups);
                String* rs = it2s(replacement_arg);
                if (rs) {
                    js_apply_replacement(buf, rs->chars, (int)rs->len,
                        s->chars, (int)s->len, match_start, match_len,
                        matches, ngroups, groups_obj);
                }
            }
            pos = match_start + match_len;
            if (match_len == 0) pos++; // avoid infinite loop on zero-length match
            if (!is_replace_all && !(rd->global)) break;
        }
        if (found_match) {
            // append remaining text
            if (pos < (int)s->len)
                strbuf_append_str_n(buf, s->chars + pos, (int)s->len - pos);
            return js_strbuf_take_item(buf);
        }
        strbuf_free(buf);
        return str;
    }

    // string-based replace
    JS_ASSIGN_OR_RETURN(search_str_item, js_to_string(search_arg));
    if (!replacement_is_func) {
        JS_ASSIGN_OR_RETURN_INTO(replacement_arg, js_to_string(replacement_arg));
    }

    if (s->len == 0 && !is_replace_all) return str;
    if (s->len == 0 && is_replace_all) {
        // "".replaceAll("", repl) — check if search is also empty
        String* search = it2s(search_str_item);
        if (!search || search->len == 0) {
            // single match at position 0, produce replacement
            if (replacement_is_func) {
                Item fn_args[3];
                fn_args[0] = ItemEmptyString;
                fn_args[1] = (Item){.item = i2it(0)};
                fn_args[2] = str;
                Item result = js_call_function(replacement_arg, make_js_undefined(), fn_args, 3);
                return js_to_string(result);
            }
            String* repl = it2s(replacement_arg);
            if (!repl || repl->len == 0) return str;
            StrBuf* buf = strbuf_new();
            js_apply_replacement(buf, repl->chars, (int)repl->len,
                "", 0, 0, 0, NULL, 0, ItemNull);
            return js_strbuf_take_item(buf);
        }
        // "".replaceAll("x", repl) where x is non-empty → no match, return ""
        return str;
    }

    String* search = it2s(search_str_item);
    if (!search || search->len == 0) {
        if (is_replace_all) {
            // replaceAll("", repl): insert replacement between every character and at start/end
            // Match positions: 0, 1, 2, ..., len (i.e. len+1 positions)
            StrBuf* buf = strbuf_new();
            int slen = (int)s->len;
            for (int pos = 0; pos <= slen; pos++) {
                if (replacement_is_func) {
                    Item fn_args[3];
                    fn_args[0] = ItemEmptyString;
                    fn_args[1] = (Item){.item = i2it(pos)};
                    fn_args[2] = str;
                    Item result = js_call_function(replacement_arg, make_js_undefined(), fn_args, 3);
                    Item result_str = js_to_string(result);
                    if (item_is_error(result)) { strbuf_free(buf); return result; }
                    if (item_is_error(result_str)) { strbuf_free(buf); return result_str; }
                    String* rs = it2s(result_str);
                    if (rs) strbuf_append_str_n(buf, rs->chars, rs->len);
                } else {
                    String* repl = it2s(replacement_arg);
                    if (repl && repl->len > 0) {
                        js_apply_replacement(buf, repl->chars, (int)repl->len,
                            s->chars, slen, pos, 0, NULL, 0, ItemNull);
                    }
                }
                if (pos < slen) strbuf_append_char(buf, s->chars[pos]);
            }
            return js_strbuf_take_item(buf);
        }
        // .replace("", repl) — single replacement at position 0
        if (replacement_is_func) {
            Item fn_args[3];
            fn_args[0] = ItemEmptyString;
            fn_args[1] = (Item){.item = i2it(0)};
            fn_args[2] = str;
            JS_ASSIGN_OR_RETURN(result, js_call_function(replacement_arg, make_js_undefined(), fn_args, 3));
            JS_ASSIGN_OR_RETURN(result_str_val, js_to_string(result));
            String* rs = it2s(result_str_val);
            StrBuf* buf = strbuf_new();
            if (rs) strbuf_append_str_n(buf, rs->chars, rs->len);
            strbuf_append_str_n(buf, s->chars, s->len);
            return js_strbuf_take_item(buf);
        }
        String* repl = it2s(replacement_arg);
        if (!repl || repl->len == 0) return str;
        StrBuf* buf = strbuf_new();
        js_apply_replacement(buf, repl->chars, (int)repl->len,
            s->chars, (int)s->len, 0, 0, NULL, 0, ItemNull);
        strbuf_append_str_n(buf, s->chars, s->len);
        return js_strbuf_take_item(buf);
    }
    if (!replacement_is_func) {
        if (is_replace_all) {
            // linear scan replaceAll: find each occurrence and build result
            String* repl = it2s(replacement_arg);
            if (!repl) return str;
            StrBuf* buf = strbuf_new();
            int pos = 0;
            bool found_any = false;
            while (pos <= (int)s->len - (int)search->len) {
                const char* found = js_str_search(s->chars + pos, s->len - pos, search->chars, search->len);
                if (!found) break;
                found_any = true;
                int match_start = (int)(found - s->chars);
                if (match_start > pos)
                    strbuf_append_str_n(buf, s->chars + pos, match_start - pos);
                js_apply_replacement(buf, repl->chars, (int)repl->len,
                    s->chars, (int)s->len, match_start, (int)search->len, NULL, 0, ItemNull);
                pos = match_start + (int)search->len;
            }
            if (found_any) {
                if (pos < (int)s->len)
                    strbuf_append_str_n(buf, s->chars + pos, (int)s->len - pos);
                return js_strbuf_take_item(buf);
            }
            strbuf_free(buf);
            return str;
        }
        // JS .replace() with string pattern: replace FIRST occurrence only
        {
            String* repl = it2s(replacement_arg);
            const char* found = js_str_search(s->chars, s->len, search->chars, search->len);
            if (!found) return str;
            int match_start = (int)(found - s->chars);
            int match_len = (int)search->len;
            StrBuf* buf2 = strbuf_new();
            if (match_start > 0) strbuf_append_str_n(buf2, s->chars, match_start);
            if (repl && repl->len > 0) {
                // v46: process $-substitution patterns
                js_apply_replacement(buf2, repl->chars, (int)repl->len,
                    s->chars, (int)s->len, match_start, match_len, NULL, 0, ItemNull);
            }
            int after = match_start + match_len;
            if (after < (int)s->len) strbuf_append_str_n(buf2, s->chars + after, (int)s->len - after);
            return js_strbuf_take_item(buf2);
        }
    }
    // string search with function callback
    StrBuf* buf = strbuf_new();
    int pos = 0;
    bool found_any = false;
    while (pos <= (int)s->len - (int)search->len) {
        const char* found = js_str_search(s->chars + pos, s->len - pos, search->chars, search->len);
        if (!found) break;
        found_any = true;
        int match_start = (int)(found - s->chars);
        if (match_start > pos)
            strbuf_append_str_n(buf, s->chars + pos, match_start - pos);
        // call function(match, offset, originalString)
        Item fn_args[3];
        fn_args[0] = search_str_item; // the matched string == search string
        fn_args[1] = (Item){.item = i2it(match_start)};
        fn_args[2] = str;
        Item result = js_call_function(replacement_arg, make_js_undefined(), fn_args, 3);
        if (item_is_error(result)) { strbuf_free(buf); return result; }
        Item result_str = js_to_string(result);
        if (item_is_error(result_str)) { strbuf_free(buf); return result_str; }
        String* rs = it2s(result_str);
        if (rs) strbuf_append_str_n(buf, rs->chars, rs->len);
        pos = match_start + (int)search->len;
        if (!is_replace_all) break;
    }
    if (found_any) {
        if (pos < (int)s->len)
            strbuf_append_str_n(buf, s->chars + pos, (int)s->len - pos);
        return js_strbuf_take_item(buf);
    }
    strbuf_free(buf);
    return str;
}

static Item js_string_matchall_get_flags(Item rx) {
    Item flags_key = js_name_item("flags", 5);
    JS_ASSIGN_OR_RETURN(flags_val, js_get_key_default(rx, flags_key));
    if (get_type_id(rx) == LMD_TYPE_MAP && js_class_id(rx) == JS_CLASS_REGEXP &&
        get_type_id(flags_val) == LMD_TYPE_STRING) {
        Item proto = js_get_regexp_prototype();
        if (get_type_id(proto) == LMD_TYPE_MAP) {
            // protocol reads need the descriptor fields, not a guest descriptor object per match.
            JsPropertyDescriptor descriptor = {};
            if (js_get_own_property_descriptor(proto, "flags", 5, &descriptor)) {
                if (descriptor.flags & JS_PD_HAS_GET) {
                    Item getter = descriptor.getter;
                    if (getter.item == ItemNull.item || getter.item == ITEM_JS_UNDEFINED ||
                        get_type_id(getter) == LMD_TYPE_UNDEFINED || get_type_id(getter) == LMD_TYPE_NULL) {
                        return make_js_undefined();
                    }
                    if (js_is_callable(getter)) {
                        return js_call_accessor_getter(getter, rx);
                    }
                }
                if ((descriptor.flags & JS_PD_HAS_VALUE) && descriptor.value.item != ItemNull.item)
                    return descriptor.value;
            }
        }
    }
    return flags_val;
}
