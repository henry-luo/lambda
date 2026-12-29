#pragma once
#include "js_builtin_catalog.hpp"

// D7.2.2. Operation is fixed by the installed callable. The two realms
// supply different property, conversion and error capabilities.
template<JsStringIntrinsicOp operation>
Item js_regexp_string_query(Item receiver, Item pattern, const JsRegExpOps* ops);
template<JsBuiltinId operation>
Item js_regexp_protocol_with_ops(Item receiver, Item* args, int argc, const JsRegExpOps* ops);
template<JsBuiltinId operation>
bool mvp_lmd_regexp_intrinsic(Item receiver, Item argument, Item* result,
    Item second = Item{.item = ITEM_JS_UNDEFINED});
template<JsBuiltinId operation>
Item js_weak_method_with_ops(Item receiver, Item* args, int count, const JsCollectionOps* ops);
template<JsBuiltinId operation>
Item js_set_operation_with_ops(Item receiver, Item other,
    const JsCollectionOps* ops, const JsCollectionStorageOps* storage);

#define JS_REGEXP_FLAGS(M) \
    M(GLOBAL, global, "global", global) \
    M(IGNORECASE, ignorecase, "ignoreCase", ignore_case) \
    M(MULTILINE, multiline, "multiline", multiline) \
    M(DOTALL, dotall, "dotAll", dot_all) \
    M(UNICODE, unicode, "unicode", unicode) \
    M(UNICODE_SETS, unicode_sets, "unicodeSets", unicode_sets) \
    M(STICKY, sticky, "sticky", sticky) \
    M(HASINDICES, hasindices, "hasIndices", has_indices)
#define JS_REGEXP_PROTOCOLS(M) \
    M(EXEC) M(TEST) M(TO_STRING) M(GET_FLAGS) \
    M(SYMBOL_MATCH) M(SYMBOL_SEARCH) M(SYMBOL_SPLIT) M(SYMBOL_REPLACE)
#define JS_SET_OPERATIONS(M) \
    M(INTERSECTION, intersection) M(UNION, union) M(DIFFERENCE, difference) \
    M(SYM_DIFF, symmetric_difference) M(IS_SUBSET, is_subset) \
    M(IS_SUPERSET, is_superset) M(IS_DISJOINT, is_disjoint)
