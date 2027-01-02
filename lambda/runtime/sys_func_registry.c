// sys_func_registry.c — single source of truth for all system function metadata
// Phase 3: Unified Registry (configuration-driven code generation)
//
// This file consolidates:
//   - sys_funcs[] from build_ast.cpp (AST builder metadata)
//   - func_list[] fn_*/pn_* entries from mir.c (JIT import pointers)
//   - native math and binary function metadata used by MIR Direct
//
// Adding a new system function now requires editing ONLY this file.
// When built for the IO dylib (LAMBDA_IO_STATIC_VALUES defined), all function pointers
// resolve to a dummy stub via FPTR()/NPTR() macros.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdbool.h>
#include <setjmp.h>
#include "../lambda.hpp"
#include "sys_func_registry.h"

LambdaEffectMask sys_func_effect_bound(const SysFuncInfo* info) {
    if (!info) return LAMBDA_EFFECT_UNRESTRICTED;
    // These legacy rows have functional calling conventions but acquire resources.
    if (info->fn == SYSFUNC_INPUT1 || info->fn == SYSFUNC_INPUT2)
        return LAMBDA_EFFECT_UNRESTRICTED;
    if (!info->is_proc) return 0;
    if (info->declared_effects) return info->declared_effects;
    switch (info->fn) {
    case SYSPROC_UUID: return LAMBDA_EFFECT_RANDOM;
    case SYSPROC_NOW:
    case SYSPROC_TODAY:
    case SYSPROC_CLOCK: return LAMBDA_EFFECT_CLOCK;
    case SYSPROC_PRINT: return LAMBDA_EFFECT_PRINT;
    default: return LAMBDA_EFFECT_UNRESTRICTED;
    }
}
#include "lambda-error.h"
#include "concurrency.h"
#include "runtime-state.h"
#include "sysinfo.h"
#include "side_stack.h"
#include "recovery_frame.h"
#include "../js/js_test262_fast_paths.h"
#include "../js/js_exec_profile.h"

// External Type globals (defined in lambda-data.cpp)
extern Type TYPE_NULL, TYPE_BOOL, TYPE_INT, TYPE_INT64, TYPE_FLOAT, TYPE_COMPLEX;
extern Type TYPE_STRING, TYPE_SYMBOL, TYPE_DTIME, TYPE_ANY, TYPE_ERROR, TYPE_TYPE, TYPE_MAP;
extern Type TYPE_NUMBER, TYPE_DECIMAL, TYPE_BINARY;
// The registry is C while TypeArray is a C++ extension of Type. The exported
// object's Type prefix is enough here; AST consumers see the full TypeArray.
extern Type TYPE_ARRAY;
// NOTE: do NOT reach for `TYPE_LIST` as a success_type here. It is a bare
// `Type` singleton ({.type_id = LMD_TYPE_ARRAY}), but consumers of an
// ARRAY-typed Type* cast it to `TypeArray*` and read `->nested` — past the end
// of the global. ASan catches it as a global-buffer-overflow. An array success
// type needs a real TypeArray instance, not the singleton.

// ============================================================================
// Runtime-only declarations (not needed for dylib / AST metadata builds)
// ============================================================================
#ifndef LAMBDA_IO_STATIC_VALUES
#include "lib/stringbuf.h"
#include "lambda/core/lambda-path.h"

// aliased function declarations (actual names differ from JIT import names)
extern Symbol* fn_symbol(Item item);     // JIT name: fn_symbol1
extern Item lambda_split_spans(Item, Item);
extern Item lambda_span_field(Item, Item, Item, int64_t);
extern Item lambda_span_len(Item, Item);
extern Item lambda_span_compare(Item, Item, Item, int64_t);
extern Item lambda_span_find(Item, Item, Item);
extern Item lambda_span_slice(Item, Item, Item, Item);
extern Item lambda_span_int(Item, Item);
extern Item fn_split(Item str, Item sep); // JIT name: fn_split2
extern Item fn_replace(Item str, Item old_str, Item new_str); // JIT name: fn_replace3
extern Item fn_replace4(Item str, Item old_str, Item new_str, Item options);

// super property access (js_runtime.cpp)
extern Item js_execution_interrupt_status(void);
extern Item js_super_instance_method_get(Item receiver, Item key);
// Tune8 §2.2: super_property_set takes an explicit strict flag; the
// non_strict variant has been removed.
extern Item js_jube_member_get_by_ordinal(Item receiver, int64_t slot,
    int64_t ordinal, Item key);
extern Item js_jube_member_set_by_ordinal(Item receiver, int64_t slot,
    int64_t ordinal, Item key, Item value, int64_t strict);
extern Item js_jube_member_call_by_ordinal(Item receiver, int64_t slot,
    int64_t ordinal, Item key, Item* args, int64_t argc);
extern Item js_create_data_property(Item obj, Item name, Item value);
extern bool js_for_in_key_is_live(Item object, Item key);
extern Item js_get_async_iterator(Item iterable);
extern Item js_async_iterator_step_result(Item record);
extern Item js_iterator_result_done(Item result);
extern Item js_iterator_result_value(Item result);
extern Item js_async_iterator_close_result(Item iterator);
extern Item js_async_iterator_record_close_result(Item record);
extern bool js_async_iterator_close_needs_await(Item result);
extern bool js_is_object_value(Item value);
// super() for class-expression superclasses: handles FUNC and MAP (class object) callee




// super() for native parent constructors: merges returned object's own props onto `this`


extern Item js_array_new_from_static_items(const Item* items, int length);
struct JsStaticObjectProperty;
extern Item js_object_new_from_static_properties(
    const struct JsStaticObjectProperty* properties, int length);
struct JsStaticLiteralRecipe;
extern Item js_static_literal_from_recipe(
    const struct JsStaticLiteralRecipe* recipe);



extern Item js_get_lexical_this_binding(void);

extern void js_mark_derived_constructor_func(Item fn_item);
extern void js_set_function_home_class(Item fn_item, Item home_class);
extern Item js_setImmediate_with_args(Item callback, Item args_array);

// Symbol key check for typed array P9 guard (js_runtime.cpp)
extern int64_t js_key_is_symbol_c(Item key);

// v90: BigInt constructor (js_runtime.cpp)
extern Item js_bigint_constructor(Item value);
extern Item js_to_numeric(Item value);
extern Item js_check_capture_binding(Item value, NameId name_id, int64_t len);
extern Item js_bigint_as_int_n(Item bits_item, Item bigint_item);
extern Item js_bigint_as_uint_n(Item bits_item, Item bigint_item);
extern Item js_increment_numeric(Item numeric);
extern Item js_decrement_numeric(Item numeric);
extern Item js_number_function(Item value);
extern Item js_typed_array_set_numeric_key(Item ta, double index, Item value);
// BigInt creation (lambda-decimal.cpp)
extern Item bigint_from_int64(int64_t val);
extern Item bigint_from_string(const char* str, int len);

// view/edit template apply
extern Item fn_apply1(Item target);
extern Item fn_apply2(Item target, Item options);

// template state store (reactive UI Phase 2)
extern Item tmpl_state_get(Item model_item, const char* template_ref, const char* state_name);
extern void tmpl_state_set(Item model_item, const char* template_ref,
                           const char* state_name, Item value);
extern Item tmpl_state_get_or_init(Item model_item, const char* template_ref,
                                   const char* state_name, Item default_value);
extern bool tmpl_state_has(Item model_item, const char* template_ref, const char* state_name);

// render map (reactive UI Phase 3 — observer-based reconciliation)
extern void render_map_record(Item source_item, const char* template_ref,
                              Item result_node, Item parent_result, int child_index);
extern void render_map_mark_dirty(Item source_item, const char* template_ref);
extern bool render_map_has_dirty(void);
extern int render_map_retransform(void);
extern Item render_map_get_result(Item source_item, const char* template_ref);

// edit bridge (reactive UI Phase 4 — MarkEditor integration)
extern int edit_bridge_init(void* input_ptr);
extern void edit_bridge_destroy(void);
extern bool edit_bridge_active(void);
extern Item edit_map_update(Item map, const char* key, Item value);
extern Item edit_map_delete(Item map, const char* key);
extern Item edit_elmt_update_attr(Item element, const char* attr_name, Item value);
extern Item edit_elmt_delete_attr(Item element, const char* attr_name);
extern Item edit_elmt_insert_child(Item element, int index, Item child);
extern Item edit_elmt_delete_child(Item element, int index);
extern Item edit_elmt_replace_child(Item element, int index, Item new_child);
extern Item edit_array_set(Item array, int64_t index, Item value);
extern Item edit_array_insert(Item array, int64_t index, Item value);
extern Item edit_array_delete(Item array, int64_t index);
extern Item edit_array_append(Item array, Item value);
extern Item pdf_parse_content_stream(Item bytes);
extern Item fn_pdf_parse_content_stream(Item bytes);
extern Item fn_ps_scan(Item source, Item offset, Item limits);
extern Item fn_ps_read(Item source, Item offset, Item options);
extern Item fn_ps_png(Item planes, Item geometry, Item limits);
extern Item fn_pdf_register_svg_image_resolver(Item svg_item, Item pdf_item);
extern int edit_commit(const char* description);
extern bool edit_undo(void);
extern bool edit_redo(void);
extern Item edit_current(void);
extern void* edit_session_new(Item root, void* schema);
extern void* edit_session_new_with_input(void* input_ptr, Item root, void* schema);
extern void edit_session_destroy(void* session);
extern bool edit_session_exec(void* session, const char* cmd_name, Item args);
extern Item edit_session_current(void* session);
typedef struct RuntimeSourcePath {
    uint32_t len;
    uint32_t* indices;
} RuntimeSourcePath;
typedef struct RuntimeSourcePos {
    RuntimeSourcePath path;
    uint32_t offset;
} RuntimeSourcePos;
extern void* edit_session_schema(void* session);
extern bool edit_session_set_selection(void* session, RuntimeSourcePos anchor, RuntimeSourcePos head);
extern RuntimeSourcePos edit_session_selection_anchor(void* session);
extern RuntimeSourcePos edit_session_selection_head(void* session);
extern void edit_session_subscribe(void* session, int kind, void* callback, void* user_data);

// edit bridge sys func wrappers
extern Item fn_undo(void);
extern Item fn_redo(void);
extern Item fn_edit_commit0(void);
extern Item lambda_decimal_binary(Item left, Item right, int64_t operation);
extern Item fn_edit_commit1(Item description);

extern Item pn_select(Item handles, Item timeout_ms);

// io.http module
extern Item pn_io_http_create_server(Item config);
extern Item pn_io_http_listen(Item server, Item port);
extern Item pn_io_http_route(Item server, Item method, Item path, Item handler);
extern Item pn_io_http_use(Item server, Item middleware);
extern Item pn_io_http_static(Item server, Item url_path, Item dir_path);
extern Item pn_io_http_stop(Item server);
extern Item pn_mcp_request(Item endpoint, Item method, Item params);
extern Item pn_mcp_call_tool(Item endpoint, Item name, Item arguments);

// target_equal is in target.cpp (C++ linkage)
extern bool target_equal(Target* a, Target* b);

// JS runtime functions
#include "../js/js_runtime.h"
#include "../ts/ts_runtime.h"
#ifdef LAMBDA_BASH
#include "../module/bash/bash_runtime.h"
#include "../module/bash/bash_expand.h"
#include "../module/bash/bash_errors.h"
#include "../module/bash/bash_arith.h"
#include "../module/bash/bash_redir.h"
#include "../module/bash/bash_exec.h"
#include "../module/bash/bash_builtins_ext.h"
#include "../module/bash/bash_cond.h"
#include "../module/bash/bash_heredoc.h"
#endif
#ifdef LAMBDA_RUBY
#include "../module/rb/rb_runtime.h"
#endif
#include "../dom/dom.h"
#include "../js/js_typed_array.h"
#include "../js/js_event_loop.h"
#include "../dom/dom_xhr.h"
// Tune8 §2.5: js_array_indexOf_int fast path retired (0 telemetry emissions);
// arr.indexOf(int) flows through the generic array method dispatcher now.
extern Item js_make_string_len(const char* str, int len);
extern Item js_string_get_int(Item str_item, int64_t index);
// Tune8 §2.5: only js_array_indexOf_int retired (0 telemetry emissions, no
// observable test262 impact). The string-shortcut retirements were reverted
// after they made 8 decodeURI/decodeURIComponent tests batch-unstable.
extern Item js_test262_decimal_to_percent_hex_string(Item n_item);
// Phase 8C: Image() constructor (defined in dom.cpp)
extern Item js_image_construct(Item width_arg, Item height_arg, int argc);

#endif // !LAMBDA_IO_STATIC_VALUES


// ============================================================================
// The Single Source of Truth: sys_func_defs[]
// ============================================================================
// Fields: {id, name, arg_count, return_type, is_proc, is_overloaded,
//          is_method_eligible, first_param_type, can_raise,
//          c_ret_type, c_arg_descs,
//          c_func_name, func_ptr,
//          native_c_name, native_func_ptr, native_returns_float, native_arg_count,
//          is_async, success_type, may_return_error}
//
// func_ptr: FPTR(fn_name) — resolves to real pointer or dummy stub
// native_func_ptr: NPTR(native_fn) — resolves to real pointer or dummy stub
// NULL means function is unimplemented or handled by special transpiler paths.

// FPTR()/NPTR() deliberately erase every system function's real signature to the
// uniform `fn_ptr` (void*(*)()) so heterogeneous functions can share one registry
// table; the matching ABI is recorded per-row (c_ret_type/c_arg_descs) and MIR calls
// each through the correct prototype at JIT dispatch. clang's -Wcast-function-type-mismatch
// fires on every such erase (~952 here) but the round-trip is sound by construction.
// Suppress it for the registry tables only; the flag stays on globally so genuinely
// suspect casts elsewhere are still reported.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wcast-function-type-mismatch"

// keep builtin metadata, but expose no entry point for an excluded capability.
#ifdef LAMBDA_NO_FILE_IO
#define PROFILE_FILE_IO_FPTR(fn) NULL
#else
#define PROFILE_FILE_IO_FPTR(fn) FPTR(fn)
#endif
#ifdef LAMBDA_IME_RESOURCE_IO
#define PROFILE_SECRET_FPTR(fn) NULL
#else
#define PROFILE_SECRET_FPTR(fn) PROFILE_FILE_IO_FPTR(fn)
#endif
#if defined(LAMBDA_NO_FILE_IO) || defined(LAMBDA_NO_SEARCH_IO)
#define PROFILE_SEARCH_IO_FPTR(fn) NULL
#else
#define PROFILE_SEARCH_IO_FPTR(fn) FPTR(fn)
#endif
#if defined(LAMBDA_NO_FILE_IO) || defined(LAMBDA_IME_RESOURCE_IO) || defined(LAMBDA_NO_TASKS)
#define PROFILE_SQLITE_FPTR(fn) NULL
#else
#define PROFILE_SQLITE_FPTR(fn) FPTR(fn)
#endif
#ifdef LAMBDA_NO_NETWORK
#define PROFILE_NETWORK_FPTR(fn) NULL
#else
#define PROFILE_NETWORK_FPTR(fn) FPTR(fn)
#endif
#ifdef LAMBDA_NO_TASKS
#define PROFILE_TASKS_FPTR(fn) NULL
#else
#define PROFILE_TASKS_FPTR(fn) FPTR(fn)
#endif
#ifdef LAMBDA_NO_AMBIENT_PROVIDERS
#define PROFILE_AMBIENT_PROVIDERS_FPTR(fn) NULL
#else
#define PROFILE_AMBIENT_PROVIDERS_FPTR(fn) FPTR(fn)
#endif
#ifdef LAMBDA_NO_PDF
#define PROFILE_PDF_FPTR(fn) NULL
#else
#define PROFILE_PDF_FPTR(fn) FPTR(fn)
#endif
#ifdef LAMBDA_NO_PHYSICS
#define PROFILE_PHYSICS_FPTR(fn) NULL
#else
#define PROFILE_PHYSICS_FPTR(fn) FPTR(fn)
#endif

#ifdef LAMBDA_NO_JS
#define PROFILE_JS_FPTR(fn) NULL
#else
#define PROFILE_JS_FPTR(fn) FPTR(fn)
#endif

#ifdef LAMBDA_NO_IMAGE_PROCESSING
#define PROFILE_IMAGE_PROCESSING_FPTR(fn) NULL
#else
#define PROFILE_IMAGE_PROCESSING_FPTR(fn) FPTR(fn)
#endif
#if defined(LAMBDA_NO_FILE_IO) || defined(LAMBDA_NO_IMAGE_IO) || defined(LAMBDA_NO_IMAGE_PROCESSING)
#define PROFILE_IMAGE_IO_FPTR(fn) NULL
#else
#define PROFILE_IMAGE_IO_FPTR(fn) FPTR(fn)
#endif
#ifdef LAMBDA_NO_EDIT_HISTORY
#define PROFILE_EDIT_HISTORY_FPTR(fn) NULL
#else
#define PROFILE_EDIT_HISTORY_FPTR(fn) FPTR(fn)
#endif
#ifdef LAMBDA_NO_EMIT
#define PROFILE_EMIT_FPTR(fn) NULL
#else
#define PROFILE_EMIT_FPTR(fn) FPTR(fn)
#endif

// result relation, argument index, var mask/bounds, reads_args, null-on-invalid
#define TOTAL_QUERY_RESULT(kind) kind, 0, 0, NULL, false, true

SysFuncInfo sys_func_defs[] = {
    {SYSFUNC_PHYSICS_SIMULATE, "physics_simulate", 2, &TYPE_MAP, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_physics_simulate", PROFILE_PHYSICS_FPTR(fn_physics_simulate), NULL, NULL, false, 0,
     false, NULL, true},
    {SYSFUNC_PHYSICS_VALIDATE, "physics_validate", 1, &TYPE_BOOL, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_physics_validate", PROFILE_PHYSICS_FPTR(fn_physics_validate), NULL, NULL, false, 0,
     false, NULL, true},
    {SYSFUNC_PHYSICS_QUERY, "physics_query", 2, &TYPE_ARRAY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_physics_query", PROFILE_PHYSICS_FPTR(fn_physics_query), NULL, NULL, false, 0,
     false, NULL, true},
    {SYSFUNC_NAVIGATION_PATH, "navigation_path", 4, &TYPE_MAP, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_navigation_path", FPTR(fn_navigation_path), NULL, NULL, false, 0,
     false, NULL, true},
    {SYSFUNC_NAVIGATION_VALIDATE, "navigation_validate", 1, &TYPE_BOOL, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_navigation_validate", FPTR(fn_navigation_validate), NULL, NULL, false, 0,
     false, NULL, true},
    // ========================================================================
    // Type/conversion functions — all method-eligible
    // ========================================================================
    {SYSFUNC_LEN, "len", 1, &TYPE_INT, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_len_checked", FPTR(fn_len_checked), NULL, NULL, false, 0,
     false, &TYPE_INT, false},
    // S8.3.3v3: count shares len's boxed success/error ABI.
    {SYSFUNC_COUNT, "count", 1, &TYPE_INT, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_count_checked", FPTR(fn_count_checked), NULL, NULL, false, 0,
     false, &TYPE_INT, false},

    // content(e) returns a read-only VIEW over the element's content items, so
    // `len(content(e))` is the child count and `content(e)[i]` the child index
    // walk that `len(e)`-based indexing can no longer provide (LR09-9).
    {SYSFUNC_CONTENT, "content", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_content", FPTR(fn_content), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_TYPE, "type", 1, &TYPE_TYPE, false, false, true, LMD_TYPE_ANY, false,
     C_RET_TYPE_PTR, NULL, "fn_type", FPTR(fn_type), NULL, NULL, false, 0},

    {SYSFUNC_NAME, "name", 1, &TYPE_SYMBOL, false, false, true, LMD_TYPE_ANY, false,
     C_RET_SYMBOL, NULL, "fn_name", FPTR(fn_name), NULL, NULL, false, 0},

    {SYSFUNC_INT, "int", 1, &TYPE_INT, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_int", FPTR(fn_int), NULL, NULL, false, 0,
     false, &TYPE_INT, true},

    // `i64` is the one surface spelling of this type (S2.1.1): the former
    // `int64` conversion row was dropped with the `int64` type spelling, so
    // the annotation and the conversion agree on one name. Every sibling —
    // i8/i16/i32/u8/u16/u32/u64/f32 — is callable as a conversion; i64 maps
    // to LMD_TYPE_INT64 rather than the NUM_SIZED family that makes the
    // others callable, so it needs this explicit row.
    {SYSFUNC_INT64, "i64", 1, &TYPE_INT64, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_int64", FPTR(fn_int64), NULL, NULL, false, 0,
     false, &TYPE_INT64, true},

    {SYSFUNC_FLOAT, "float", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_float", FPTR(fn_float), NULL, NULL, false, 0,
     false, &TYPE_FLOAT, true},

    {SYSFUNC_COMPLEX, "complex", 1, &TYPE_COMPLEX, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_complex1", FPTR(fn_complex1), NULL, NULL, false, 0},

    {SYSFUNC_COMPLEX2, "complex", 2, &TYPE_COMPLEX, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_complex2", FPTR(fn_complex2), NULL, NULL, false, 0},

    // LR07-18: a non-complex operand returns an error, so a call types `T | error` and stays boxed (S7.8.1)
    {SYSFUNC_REAL, "real", 1, &TYPE_FLOAT, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_real", FPTR(fn_real), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_FLOAT, /* may_error */ true},

    // LR07-18: a non-complex operand returns an error, so a call types `T | error` and stays boxed (S7.8.1)
    {SYSFUNC_IMAG, "imag", 1, &TYPE_FLOAT, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_imag", FPTR(fn_imag), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_FLOAT, /* may_error */ true},

    {SYSFUNC_CONJ, "conj", 1, &TYPE_COMPLEX, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_conj", FPTR(fn_conj), NULL, NULL, false, 0},

    {SYSFUNC_DECIMAL, "decimal", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_decimal", FPTR(fn_decimal), NULL, NULL, false, 0,
     false, &TYPE_DECIMAL, true},

    {SYSFUNC_BINARY, "binary", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_binary", FPTR(fn_binary), NULL, NULL, false, 0,
     false, &TYPE_BINARY, true, SYS_RESULT_OPTIONAL},

    {SYSFUNC_BINARY_DECODE, "binary_decode", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "fn_binary_decode", FPTR(fn_binary_decode), NULL, NULL, false, 0,
     false, NULL, true},

    {SYSFUNC_BINARY_DECODE_AT, "binary_decode_at", 3, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "fn_binary_decode_at", FPTR(fn_binary_decode_at), NULL, NULL, false, 0,
     false, NULL, true},
    {SYSFUNC_BINARY_ENCODE, "binary_encode", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "fn_binary_encode", FPTR(fn_binary_encode), NULL, NULL, false, 0,
     false, NULL, true},
    {SYSFUNC_BINARY_SIZE, "binary_size", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "fn_binary_size", FPTR(fn_binary_size), NULL, NULL, false, 0,
     false, NULL, true},
    {SYSFUNC_BINARY_BYTES, "binary_bytes", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "fn_binary_bytes", FPTR(fn_binary_bytes), NULL, NULL, false, 0,
     false, NULL, true},
    {SYSFUNC_BINARY_ASSEMBLE, "binary_assemble", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "fn_binary_assemble", FPTR(fn_binary_assemble), NULL, NULL, false, 0,
     false, NULL, true},
    {SYSFUNC_USDC_PACK, "usdc_pack", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_usdc_pack", FPTR(fn_usdc_pack), NULL, NULL, false, 0,
     false, NULL, true},
    {SYSFUNC_USDC_UNPACK, "usdc_unpack", 1, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_usdc_unpack", FPTR(fn_usdc_unpack), NULL, NULL, false, 0,
     false, NULL, true},

    {SYSFUNC_NUMBER, "number", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_number", NULL, NULL, NULL, false, 0},  // unimplemented

    {SYSFUNC_STRING, "string", 1, &TYPE_STRING, false, false, true, LMD_TYPE_ANY, false,
     C_RET_STRING, NULL, "fn_string", FPTR(fn_string), NULL, NULL, false, 0},

    {SYSFUNC_SYMBOL, "symbol", 1, &TYPE_SYMBOL, false, true, true, LMD_TYPE_ANY, false,
     C_RET_SYMBOL, NULL, "fn_symbol1", FPTR(fn_symbol), NULL, NULL, false, 0},

    // LR07-18: an invalid operand returns an error, so a call types `T | error` and stays boxed (S7.8.1)
    {SYSFUNC_SYMBOL2, "symbol", 2, &TYPE_SYMBOL, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_symbol2", FPTR(fn_symbol2), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_SYMBOL, /* may_error */ true},

    // ========================================================================
    // DateTime functions — overloaded with arg count suffix
    // ========================================================================
    {SYSFUNC_DATETIME0, "datetime", 0, &TYPE_DTIME, false, true, false, LMD_TYPE_ANY, false,
     C_RET_DTIME, NULL, "fn_datetime0", PROFILE_AMBIENT_PROVIDERS_FPTR(fn_datetime0), NULL, NULL, false, 0},

    {SYSFUNC_DATETIME, "datetime", 1, &TYPE_DTIME, false, true, true, LMD_TYPE_ANY, false,
     C_RET_DTIME, NULL, "fn_datetime1", FPTR(fn_datetime1), NULL, NULL, false, 0},

    {SYSFUNC_DATE0, "date", 0, &TYPE_DTIME, false, true, false, LMD_TYPE_ANY, false,
     C_RET_DTIME, NULL, "fn_date0", PROFILE_AMBIENT_PROVIDERS_FPTR(fn_date0), NULL, NULL, false, 0},

    {SYSFUNC_DATE, "date", 1, &TYPE_DTIME, false, true, true, LMD_TYPE_DTIME, false,
     C_RET_DTIME, NULL, "fn_date1", FPTR(fn_date1), NULL, NULL, false, 0},

    {SYSFUNC_DATE3, "date", 3, &TYPE_DTIME, false, true, false, LMD_TYPE_ANY, false,
     C_RET_DTIME, NULL, "fn_date3", FPTR(fn_date3), NULL, NULL, false, 0},

    {SYSFUNC_TIME0, "time", 0, &TYPE_DTIME, false, true, false, LMD_TYPE_ANY, false,
     C_RET_DTIME, NULL, "fn_time0", PROFILE_AMBIENT_PROVIDERS_FPTR(fn_time0), NULL, NULL, false, 0},

    {SYSFUNC_TIME, "time", 1, &TYPE_DTIME, false, true, true, LMD_TYPE_DTIME, false,
     C_RET_DTIME, NULL, "fn_time1", FPTR(fn_time1), NULL, NULL, false, 0},

    {SYSFUNC_TIME3, "time", 3, &TYPE_DTIME, false, true, false, LMD_TYPE_ANY, false,
     C_RET_DTIME, NULL, "fn_time3", FPTR(fn_time3), NULL, NULL, false, 0},

    {SYSFUNC_JUSTNOW, "justnow", 0, &TYPE_DTIME, false, false, false, LMD_TYPE_ANY, false,
     C_RET_DTIME, NULL, "fn_justnow", PROFILE_AMBIENT_PROVIDERS_FPTR(fn_justnow), NULL, NULL, false, 0},

    // ========================================================================
    // Collection functions
    // ========================================================================
    {SYSFUNC_SET, "set", -1, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_set", NULL, NULL, NULL, false, 0},  // variadic, unimplemented

    // S7.10.7: invalid inputs return null; error operands keep their error lane.
    {SYSFUNC_SLICE, "slice", 2, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_slice2", FPTR(fn_slice2), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ true,
     /* result */ TOTAL_QUERY_RESULT(SYS_RESULT_SLICE_OF_ARGUMENT)},

    // S7.10.7: invalid inputs return null; error operands keep their error lane.
    {SYSFUNC_SLICE, "slice", 3, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_slice3", FPTR(fn_slice3), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ true,
     /* result */ TOTAL_QUERY_RESULT(SYS_RESULT_SLICE_OF_ARGUMENT)},

    {SYSFUNC_VIEW, "subview", 3, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_subview", FPTR(fn_subview), NULL, NULL, false, 0},

    // an error operand returns the error (S7.9.3): `bool | error`, as any/all
    {SYSFUNC_IS_VIEW, "is_view", 1, &TYPE_BOOL, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_is_view", FPTR(fn_is_view), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_BOOL, /* may_error */ true},

    {SYSFUNC_RESHAPE, "reshape", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_reshape", FPTR(fn_reshape), NULL, NULL, false, 0},

    {SYSFUNC_SHAPE, "shape", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_shape", FPTR(fn_shape), NULL, NULL, false, 0},

    // LR07-18: an error operand returns an error, so a call types `T | error` and stays boxed (S7.8.1)
    {SYSFUNC_NDIM, "ndim", 1, &TYPE_INT, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_ndim", FPTR(fn_ndim), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_INT, /* may_error */ true,
     /* result */ SYS_RESULT_FIXED},

    {SYSFUNC_TRANSPOSE, "transpose", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_transpose", FPTR(fn_transpose), NULL, NULL, false, 0},

    {SYSFUNC_FLATTEN, "flatten", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_flatten", FPTR(fn_flatten), NULL, NULL, false, 0},

    {SYSFUNC_RAVEL, "ravel", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_ravel", FPTR(fn_ravel), NULL, NULL, false, 0},

    {SYSFUNC_MATMUL, "matmul", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_matmul", FPTR(fn_matmul), NULL, NULL, false, 0},

    {SYSFUNC_CONCAT, "concat", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_concat", FPTR(fn_concat), NULL, NULL, false, 0},

    {SYSFUNC_STACK, "stack", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_stack", FPTR(fn_stack), NULL, NULL, false, 0},

    // push(arr, val) — append to a growable generic array in place (amortized O(1)).
    // Procedural: mutates arr and returns it. Replaces chunked-vector + .sz workarounds.
    {SYSPROC_PUSH, "push", 2, &TYPE_ANY, true, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "pn_push", FPTR(pn_push), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_ANY, /* may_error */ true},

    // splice(arr, start, count) — remove `count` elements at `start` from a growable
    // generic array, in place (shift the tail down, shrink length). Procedural: mutates
    // arr and returns it. Enables pop/dequeue/middle-removal without a chunked + .sz wrapper.
    {SYSPROC_SPLICE, "splice", 3, &TYPE_ANY, true, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "pn_splice", FPTR(pn_splice), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_ANY, /* may_error */ true},

    // image stencil engine (windowed neighbourhood ops over ArrayNum)
    {SYSPROC_IMAGE_STORAGE, "image_storage", 1, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "pn_image_storage", PROFILE_IMAGE_PROCESSING_FPTR(pn_image_storage), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_IMAGE_EDIT, "image_edit", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_image_edit", PROFILE_IMAGE_PROCESSING_FPTR(fn_image_edit), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_IMAGE_CAPABILITIES, "image_capabilities", 0, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_image_capabilities", PROFILE_IMAGE_IO_FPTR(fn_image_capabilities), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_IMAGE_WRITE_REGION, "image_write_region", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_image_write_region", PROFILE_IMAGE_PROCESSING_FPTR(fn_image_write_region), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_IMAGE_PATCH, "image_patch", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_image_patch", PROFILE_IMAGE_PROCESSING_FPTR(fn_image_patch), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_IMAGE_ENCODE, "image_encode", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_image_encode", PROFILE_IMAGE_IO_FPTR(fn_image_encode), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_IMAGE_DECODE, "image_decode", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_image_decode", PROFILE_IMAGE_IO_FPTR(fn_image_decode), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_IMAGE_RENDER, "image_render", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_image_render", PROFILE_IMAGE_PROCESSING_FPTR(fn_image_render), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_IMAGE_RASTER, "image_raster", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_image_raster", PROFILE_IMAGE_PROCESSING_FPTR(fn_image_raster), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_IMAGE_REGION, "image_region", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_image_region", PROFILE_IMAGE_PROCESSING_FPTR(fn_image_region), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_CONVOLVE, "convolve", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_convolve", PROFILE_IMAGE_PROCESSING_FPTR(fn_convolve), NULL, NULL, false, 0},
    {SYSFUNC_BLUR, "blur", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_blur", PROFILE_IMAGE_PROCESSING_FPTR(fn_blur), NULL, NULL, false, 0},
    {SYSFUNC_IMAGE_PROCESS, "image_process", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_image_process", PROFILE_IMAGE_PROCESSING_FPTR(fn_image_process), NULL, NULL, false, 0,
     false, &TYPE_ANY, true},
    {SYSFUNC_ERODE, "erode", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_erode", PROFILE_IMAGE_PROCESSING_FPTR(fn_erode), NULL, NULL, false, 0},
    {SYSFUNC_DILATE, "dilate", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_dilate", PROFILE_IMAGE_PROCESSING_FPTR(fn_dilate), NULL, NULL, false, 0},
    {SYSFUNC_MEDIAN_FILT, "median_filter", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_median_filter", PROFILE_IMAGE_PROCESSING_FPTR(fn_median_filter), NULL, NULL, false, 0},
    {SYSFUNC_MAXPOOL, "maxpool", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_maxpool", PROFILE_IMAGE_PROCESSING_FPTR(fn_maxpool), NULL, NULL, false, 0},
    {SYSFUNC_AVGPOOL, "avgpool", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_avgpool", PROFILE_IMAGE_PROCESSING_FPTR(fn_avgpool), NULL, NULL, false, 0},

    // image I/O bridge
    {SYSFUNC_LOAD_IMAGE, "load", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_load", PROFILE_IMAGE_IO_FPTR(fn_load), NULL, NULL, false, 0},
    // a bad image, path, or write fails with an ordinary error, as any/all
    {SYSFUNC_SAVE_IMAGE, "save", 2, &TYPE_BOOL, false, false, true, LMD_TYPE_BOOL, false,
     C_RET_ITEM, NULL, "fn_save", PROFILE_IMAGE_IO_FPTR(fn_save), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_BOOL, /* may_error */ true},
    {SYSFUNC_AS_FLOAT, "as_float", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_as_float", PROFILE_IMAGE_PROCESSING_FPTR(fn_as_float), NULL, NULL, false, 0},
    {SYSFUNC_AS_UBYTE, "as_ubyte", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_as_ubyte", PROFILE_IMAGE_PROCESSING_FPTR(fn_as_ubyte), NULL, NULL, false, 0},

    // point / colour / geometric image ops
    {SYSFUNC_INVERT, "invert", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_invert", PROFILE_IMAGE_PROCESSING_FPTR(fn_invert), NULL, NULL, false, 0},
    {SYSFUNC_GAMMA, "gamma", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_gamma", PROFILE_IMAGE_PROCESSING_FPTR(fn_gamma), NULL, NULL, false, 0},
    {SYSFUNC_THRESHOLD, "threshold", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_threshold", PROFILE_IMAGE_PROCESSING_FPTR(fn_threshold), NULL, NULL, false, 0},
    {SYSFUNC_GRAYSCALE, "grayscale", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_grayscale", PROFILE_IMAGE_PROCESSING_FPTR(fn_grayscale), NULL, NULL, false, 0},
    {SYSFUNC_FLIP, "flip", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_flip", PROFILE_IMAGE_PROCESSING_FPTR(fn_flip), NULL, NULL, false, 0},
    {SYSFUNC_ROT90, "rot90", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_rot90", PROFILE_IMAGE_PROCESSING_FPTR(fn_rot90), NULL, NULL, false, 0},
    {SYSFUNC_CROP, "crop", 3, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_crop", PROFILE_IMAGE_PROCESSING_FPTR(fn_crop), NULL, NULL, false, 0},

    // histogram / segmentation / resize / warp
    {SYSFUNC_HISTOGRAM, "histogram", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_histogram", PROFILE_IMAGE_PROCESSING_FPTR(fn_histogram), NULL, NULL, false, 0},
    {SYSFUNC_OTSU, "otsu", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_otsu", PROFILE_IMAGE_PROCESSING_FPTR(fn_otsu), NULL, NULL, false, 0},
    {SYSFUNC_LABEL, "label", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_label", PROFILE_IMAGE_PROCESSING_FPTR(fn_label), NULL, NULL, false, 0},
    {SYSFUNC_RESIZE, "resize", 3, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_resize", PROFILE_IMAGE_PROCESSING_FPTR(fn_resize), NULL, NULL, false, 0},
    {SYSFUNC_ROTATE, "rotate", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_rotate", PROFILE_IMAGE_PROCESSING_FPTR(fn_rotate), NULL, NULL, false, 0},
    {SYSFUNC_AFFINE_WARP, "affine_warp", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_affine_warp", PROFILE_IMAGE_PROCESSING_FPTR(fn_affine_warp), NULL, NULL, false, 0},

    // `bool` is only the success shape (D7.6.1): an error operand or a
    // non-sequence returns an ordinary error (S7.9.3, S7.10.4). Declaring
    // the effect types the call `bool | error`, which stays boxed (S7.8.1)
    // unless the builder proves the operand total
    // (sys_func_call_may_return_error); narrowing it into the bool lane read
    // the error as `false` on the JIT tier only.
    {SYSFUNC_ALL, "all", 1, &TYPE_BOOL, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_all", FPTR(fn_all), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_BOOL, /* may_error */ true},

    {SYSFUNC_ANY, "any", 1, &TYPE_BOOL, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_any", FPTR(fn_any), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_BOOL, /* may_error */ true},

    // min/max — 1-arg is method-eligible, 2-arg is not
    {SYSFUNC_MIN1, "min", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_min1", FPTR(fn_min1), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_ELEM_OF_ARGUMENT},

    {SYSFUNC_MIN2, "min", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_min2", FPTR(fn_min2), "fn_min2_u", NPTR(fn_min2_u), true, 2},

    {SYSFUNC_MAX1, "max", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_max1", FPTR(fn_max1), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_ELEM_OF_ARGUMENT},

    {SYSFUNC_MAX2, "max", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_max2", FPTR(fn_max2), "fn_max2_u", NPTR(fn_max2_u), true, 2},

    // Aggregation functions — method-eligible on collections
    {SYSFUNC_SUM, "sum", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_sum1", FPTR(fn_sum1), NULL, NULL, false, 0},

    {SYSFUNC_SUM2, "sum", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_sum2", FPTR(fn_sum2), NULL, NULL, false, 0},

    {SYSFUNC_AVG, "avg", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_avg1", FPTR(fn_avg1), NULL, NULL, false, 0},

    {SYSFUNC_AVG2, "avg", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_avg2", FPTR(fn_avg2), NULL, NULL, false, 0},

    // ========================================================================
    // Math functions — method-eligible on numbers
    // ========================================================================
    {SYSFUNC_ABS, "abs", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_abs", FPTR(fn_abs), "fabs", NPTR(fabs), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_ARGUMENT_NUMERIC},

    {SYSFUNC_ROUND, "round", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_round", FPTR(fn_round), "round", NPTR(round), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_ARGUMENT_NUMERIC},

    {SYSFUNC_FLOOR, "floor", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_floor", FPTR(fn_floor), "floor", NPTR(floor), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_ARGUMENT_NUMERIC},

    {SYSFUNC_CEIL, "ceil", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_ceil", FPTR(fn_ceil), "ceil", NPTR(ceil), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_ARGUMENT_NUMERIC},

    {SYSFUNC_TRUNC, "trunc", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_trunc", FPTR(fn_trunc), "trunc", NPTR(trunc), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_ARGUMENT_NUMERIC},

    {SYSFUNC_SIGN, "sign", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_sign", FPTR(fn_sign), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_INT},

    {SYSFUNC_CLIP, "clip", 3, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_clip", FPTR(fn_clip), NULL, NULL, false, 0},

    // ========================================================================
    // I/O functions — can_raise=true for functions that may fail
    // ========================================================================
    {SYSFUNC_INPUT1, "input", 1, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "fn_input1", PROFILE_FILE_IO_FPTR(fn_input1), NULL, NULL, false, 0},

    {SYSFUNC_INPUT2, "input", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "fn_input2", PROFILE_FILE_IO_FPTR(fn_input2), NULL, NULL, false, 0},

    // LR07-18: an error operand or a bad format returns an error (D7.6.1).
    // the two-argument row also admits binary GLB output (S11.4.9).
    {SYSFUNC_FORMAT1, "format", 1, &TYPE_STRING, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_format1", FPTR(fn_format1), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_STRING, /* may_error */ true},

    {SYSFUNC_FORMAT2, "format", 2, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_format2", FPTR(fn_format2), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_ANY, /* may_error */ true,
     /* result */ SYS_RESULT_FORMAT, /* argument */ 0},

    {SYSFUNC_ERROR, "error", 1, &TYPE_ERROR, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_error", FPTR(fn_error), NULL, NULL, false, 0},

    {SYSFUNC_ERROR2, "error", 2, &TYPE_ERROR, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_error2", FPTR(fn_error2), NULL, NULL, false, 0},

    // ========================================================================
    // String functions — method-eligible on strings
    // ========================================================================
    {SYSFUNC_NORMALIZE, "normalize", 1, &TYPE_STRING, false, true, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_normalize1", FPTR(fn_normalize1), NULL, NULL, false, 0},

    {SYSFUNC_NORMALIZE2, "normalize", 2, &TYPE_STRING, false, true, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_normalize2", FPTR(fn_normalize), NULL, NULL, false, 0},

    // An error or unsupported operand returns BOOL_ERROR (S7.9.3), so these
    // are `bool | error` like any/all: the raw Bool then boxes before a
    // branch or `not` could read BOOL_ERROR as truth.
    {SYSFUNC_CONTAINS, "contains", 2, &TYPE_BOOL, false, false, true, LMD_TYPE_STRING, false,
     C_RET_BOOL, NULL, "fn_contains", FPTR(fn_contains), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_BOOL, /* may_error */ true},

    {SYSFUNC_STARTS_WITH, "starts_with", 2, &TYPE_BOOL, false, false, true, LMD_TYPE_STRING, false,
     C_RET_BOOL, NULL, "fn_starts_with", FPTR(fn_starts_with), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_BOOL, /* may_error */ true},

    {SYSFUNC_ENDS_WITH, "ends_with", 2, &TYPE_BOOL, false, false, true, LMD_TYPE_STRING, false,
     C_RET_BOOL, NULL, "fn_ends_with", FPTR(fn_ends_with), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_BOOL, /* may_error */ true},

    {SYSFUNC_INDEX_OF, "index_of", 2, &TYPE_INT, false, false, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_index_of", FPTR(fn_index_of), NULL, NULL, false, 0},

    {SYSFUNC_LAST_INDEX_OF, "last_index_of", 2, &TYPE_INT, false, false, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_last_index_of", FPTR(fn_last_index_of), NULL, NULL, false, 0},

    {SYSFUNC_TRIM, "trim", 1, &TYPE_ANY, false, false, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_trim", FPTR(fn_trim), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_TEXT_SAME_AS_ARGUMENT},

    {SYSFUNC_TRIM_START, "trim_start", 1, &TYPE_ANY, false, false, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_trim_start", FPTR(fn_trim_start), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_TEXT_SAME_AS_ARGUMENT},

    {SYSFUNC_TRIM_END, "trim_end", 1, &TYPE_ANY, false, false, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_trim_end", FPTR(fn_trim_end), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_TEXT_SAME_AS_ARGUMENT},

    {SYSFUNC_LOWER, "lower", 1, &TYPE_ANY, false, false, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_lower", FPTR(fn_lower), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_TEXT_SAME_AS_ARGUMENT},

    {SYSFUNC_UPPER, "upper", 1, &TYPE_ANY, false, false, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_upper", FPTR(fn_upper), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_TEXT_SAME_AS_ARGUMENT},

    // LR07-18: an unresolvable url returns an error, so a call types `T | error` and stays boxed (S7.8.1)
    {SYSFUNC_URL_RESOLVE, "url_resolve", 2, &TYPE_STRING, false, false, false, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_url_resolve", FPTR(fn_url_resolve), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_STRING, /* may_error */ true},

    // url_encode(text): RFC 3986 percent-encoding (WebScrape E7)
    {SYSFUNC_URL_ENCODE, "url_encode", 1, &TYPE_STRING, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_url_encode", FPTR(fn_url_encode), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_STRING, /* may_error */ true},

    // hash(value, algorithm): a digest as binary (WebScrape E7, Archive AR-E7)
    {SYSFUNC_HASH, "hash", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_hash", FPTR(fn_hash), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_ANY, /* may_error */ true},

    {SYSFUNC_VERIFY_SIGNATURE, "verify_signature", 4, &TYPE_BOOL, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_verify_signature", FPTR(fn_verify_signature), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_BOOL, /* may_error */ true},

    // uuid(): a random UUID; a procedure, since each call differs
    {SYSPROC_UUID, "uuid", 0, &TYPE_STRING, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_uuid", FPTR(pn_uuid), NULL, NULL, false, 0},

    // narrow native crypto and anchored filesystem access; repository policy is script-owned.
    {SYSFUNC_IO_CRYPTO_PUBLIC, "io_crypto_public", 2, &TYPE_BINARY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_io_crypto_public", FPTR(fn_io_crypto_public), NULL, NULL, false, 0, false, &TYPE_BINARY, true},
    {SYSFUNC_IO_CRYPTO_SIGN, "io_crypto_sign", 2, &TYPE_BINARY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_io_crypto_sign", FPTR(fn_io_crypto_sign), NULL, NULL, false, 0, false, &TYPE_BINARY, true},
    {SYSFUNC_IO_CRYPTO_AGREE, "io_crypto_agree", 2, &TYPE_BINARY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_io_crypto_agree", FPTR(fn_io_crypto_agree), NULL, NULL, false, 0, false, &TYPE_BINARY, true},
    {SYSPROC_IO_CRYPTO_KEY, "io_crypto_key", 0, &TYPE_BINARY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_crypto_key", FPTR(pn_io_crypto_key), NULL, NULL, false, 0},
    {SYSPROC_IO_CRYPTO_SEAL, "io_crypto_seal", 3, &TYPE_BINARY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_crypto_seal", FPTR(pn_io_crypto_seal), NULL, NULL, false, 0},
    {SYSFUNC_IO_CRYPTO_OPEN, "io_crypto_open", 3, &TYPE_BINARY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_io_crypto_open", FPTR(fn_io_crypto_open), NULL, NULL, false, 0,
     false, &TYPE_BINARY, true, SYS_RESULT_OPTIONAL},
    {SYSFUNC_IO_CRYPTO_MAC, "io_crypto_mac", 2, &TYPE_BINARY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_io_crypto_mac", FPTR(fn_io_crypto_mac), NULL, NULL, false, 0,
     false, &TYPE_BINARY, true},
    {SYSPROC_IO_DISK_INSPECT, "io_disk_inspect", 2, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_inspect", PROFILE_FILE_IO_FPTR(pn_io_disk_inspect), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_ENTRIES, "io_disk_entries", 3, &TYPE_ARRAY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_entries", PROFILE_FILE_IO_FPTR(pn_io_disk_entries), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_CAPTURE, "io_disk_capture", 3, &TYPE_MAP, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_capture", PROFILE_FILE_IO_FPTR(pn_io_disk_capture), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_INSTALL, "io_disk_install", 4, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_install", PROFILE_FILE_IO_FPTR(pn_io_disk_install), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_ERASE, "io_disk_erase", 3, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_erase", PROFILE_FILE_IO_FPTR(pn_io_disk_erase), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_DIRECTORY, "io_disk_directory", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_directory", PROFILE_FILE_IO_FPTR(pn_io_disk_directory), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_RESOLVE, "io_disk_resolve", 1, &TYPE_STRING, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_resolve", PROFILE_FILE_IO_FPTR(pn_io_disk_resolve), NULL, NULL, false, 0},
    {SYSPROC_IO_CRYPTO_HASH_STREAM, "io_crypto_hash_stream", 2, &TYPE_MAP, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_crypto_hash_stream", PROFILE_FILE_IO_FPTR(pn_io_crypto_hash_stream), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_READ_STREAM, "io_disk_read_stream", 4, &TYPE_MAP, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_read_stream", PROFILE_FILE_IO_FPTR(pn_io_disk_read_stream), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_WRITE_STREAM, "io_disk_write_stream", 4, &TYPE_MAP, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_write_stream", PROFILE_FILE_IO_FPTR(pn_io_disk_write_stream), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_SPOOL, "io_disk_spool", 3, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_spool", PROFILE_FILE_IO_FPTR(pn_io_disk_spool), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_SPOOL_WRITE, "io_disk_spool_write", 2, &TYPE_INT, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_spool_write", PROFILE_FILE_IO_FPTR(pn_io_disk_spool_write), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_SPOOL_READ, "io_disk_spool_read", 3, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_spool_read", PROFILE_FILE_IO_FPTR(pn_io_disk_spool_read), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_SPOOL_PUBLISH, "io_disk_spool_publish", 2, &TYPE_STRING, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_spool_publish", PROFILE_FILE_IO_FPTR(pn_io_disk_spool_publish), NULL, NULL, false, 0},
    {SYSPROC_IO_DISK_WATCH, "io_disk_watch", 1, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_watch", PROFILE_SQLITE_FPTR(pn_io_disk_watch), NULL, NULL, false, 0, true},
    {SYSPROC_IO_DISK_CHANGES, "io_disk_changes", 2, &TYPE_MAP, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_changes", PROFILE_SQLITE_FPTR(pn_io_disk_changes), NULL, NULL, false, 0, true},
    {SYSPROC_IO_DISK_UNWATCH, "io_disk_unwatch", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_disk_unwatch", PROFILE_SQLITE_FPTR(pn_io_disk_unwatch), NULL, NULL, false, 0},

    {SYSFUNC_SPLIT, "split", 2, (Type*)&TYPE_ARRAY, false, true, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_split2", FPTR(fn_split), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ (Type*)&TYPE_ARRAY, /* may_error */ true,
     /* result */ TOTAL_QUERY_RESULT(SYS_RESULT_TEXT_SPLIT)},

    {SYSFUNC_SPLIT3, "split", 3, (Type*)&TYPE_ARRAY, false, true, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_split3", FPTR(fn_split3), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ (Type*)&TYPE_ARRAY, /* may_error */ true,
     /* result */ TOTAL_QUERY_RESULT(SYS_RESULT_TEXT_SPLIT)},

    {SYSFUNC_JOIN, "join", 2, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_join2", FPTR(fn_join2), NULL, NULL, false, 0},

    // S7.10.7: invalid inputs return null; error operands keep their error lane.
    {SYSFUNC_REPLACE, "replace", 3, &TYPE_ANY, false, true, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_replace3", FPTR(fn_replace), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ true,
     /* result */ TOTAL_QUERY_RESULT(SYS_RESULT_TEXT_SAME_AS_ARGUMENT)},

    // S7.10.7: invalid inputs return null; error operands keep their error lane.
    {SYSFUNC_REPLACE4, "replace", 4, &TYPE_ANY, false, true, true, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_replace4", FPTR(fn_replace4), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ true,
     /* result */ TOTAL_QUERY_RESULT(SYS_RESULT_TEXT_SAME_AS_ARGUMENT)},

    {SYSFUNC_FIND, "find", 2, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_find2", FPTR(fn_find2), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true, TOTAL_QUERY_RESULT(SYS_RESULT_FIXED)},

    {SYSFUNC_FIND3, "find", 3, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_find3", FPTR(fn_find3), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true, TOTAL_QUERY_RESULT(SYS_RESULT_FIXED)},

    {SYSFUNC_ORD, "ord", 1, &TYPE_INT, false, false, false, LMD_TYPE_STRING, false,
     C_RET_ITEM, NULL, "fn_ord", FPTR(fn_ord), NULL, NULL, false, 0},

    // LR07-18: an error operand returns an error, so a call types `T | error` and stays boxed (S7.8.1)
    {SYSFUNC_CHR, "chr", 1, &TYPE_STRING, false, false, false, LMD_TYPE_INT, false,
     C_RET_ITEM, NULL, "fn_chr", FPTR(fn_chr), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ &TYPE_STRING, /* may_error */ true},

    // Terminal layout and word policy share utf8proc's scalar metadata.
    {SYSFUNC_IO_CELL_WIDTH, "io_cell_width", 1, &TYPE_ANY, false, false, false, LMD_TYPE_INT, false,
     C_RET_ITEM, NULL, "fn_io_cell_width", FPTR(fn_io_cell_width), NULL, NULL, false, 0},
    {SYSFUNC_IO_UNICODE_CATEGORY, "io_unicode_category", 1, &TYPE_ANY, false, false, false, LMD_TYPE_INT, false,
     C_RET_ITEM, NULL, "fn_io_unicode_category", FPTR(fn_io_unicode_category), NULL, NULL, false, 0},

    // ========================================================================
    // Vector/array functions — math module
    // ========================================================================
    {SYSFUNC_PROD, "math_prod", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_prod1", FPTR(fn_math_prod1), NULL, NULL, false, 0},

    {SYSFUNC_PROD2, "math_prod", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_prod2", FPTR(fn_math_prod2), NULL, NULL, false, 0},

    {SYSFUNC_CUMSUM, "math_cumsum", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_cumsum1", FPTR(fn_math_cumsum1), NULL, NULL, false, 0},

    {SYSFUNC_CUMSUM2, "math_cumsum", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_cumsum2", FPTR(fn_math_cumsum2), NULL, NULL, false, 0},

    {SYSFUNC_CUMPROD, "math_cumprod", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_cumprod1", FPTR(fn_math_cumprod1), NULL, NULL, false, 0},

    {SYSFUNC_CUMPROD2, "math_cumprod", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_cumprod2", FPTR(fn_math_cumprod2), NULL, NULL, false, 0},

    {SYSFUNC_ARGMIN, "argmin", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_argmin", FPTR(fn_argmin), NULL, NULL, false, 0},

    {SYSFUNC_ARGMAX, "argmax", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_argmax", FPTR(fn_argmax), NULL, NULL, false, 0},

    {SYSFUNC_FILL, "fill", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_fill", FPTR(fn_fill), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ true,
     /* result */ SYS_RESULT_ARRAY_OF_ARGUMENT,
     /* result_arg_index */ 1},

    {SYSFUNC_DOT, "math_dot", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_dot", FPTR(fn_math_dot), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_NORM, "math_norm", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_norm", FPTR(fn_math_norm), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    // ========================================================================
    // Statistical functions — math module
    // ========================================================================
    {SYSFUNC_MEAN, "math_mean", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_mean1", FPTR(fn_math_mean1), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_MEAN2, "math_mean", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_mean2", FPTR(fn_math_mean2), NULL, NULL, false, 0},

    {SYSFUNC_MEDIAN, "math_median", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_median1", FPTR(fn_math_median1), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_MEDIAN2, "math_median", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_median2", FPTR(fn_math_median2), NULL, NULL, false, 0},

    {SYSFUNC_VARIANCE, "math_variance", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_variance1", FPTR(fn_math_variance1), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_VARIANCE2, "math_variance", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_variance2", FPTR(fn_math_variance2), NULL, NULL, false, 0},

    {SYSFUNC_DEVIATION, "math_deviation", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_deviation1", FPTR(fn_math_deviation1), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_DEVIATION2, "math_deviation", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_deviation2", FPTR(fn_math_deviation2), NULL, NULL, false, 0},

    // ========================================================================
    // Element-wise math functions — math module (with native C math optimization)
    // ========================================================================
    // pure scientific kernels; rank and domain failures remain boxed errors
    {SYSFUNC_ERF, "math_erf", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_erf", FPTR(fn_math_erf), "erf", NPTR(erf), true, 1,
     false, NULL, false, SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_ERFC, "math_erfc", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_erfc", FPTR(fn_math_erfc), "erfc", NPTR(erfc), true, 1,
     false, NULL, false, SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_FFT, "math_fft", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_fft", FPTR(fn_math_fft), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_IFFT, "math_ifft", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_ifft", FPTR(fn_math_ifft), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_RFFT, "math_rfft", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_rfft", FPTR(fn_math_rfft), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_IRFFT, "math_irfft", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_irfft", FPTR(fn_math_irfft), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_SOLVE, "math_solve", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_solve", FPTR(fn_math_solve), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_LSTSQ, "math_lstsq", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_lstsq", FPTR(fn_math_lstsq), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_MESH_BEVEL, "math_mesh_bevel", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_mesh_bevel", FPTR(fn_math_mesh_bevel), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_MESH_BOOLEAN, "math_mesh_boolean", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_mesh_boolean", FPTR(fn_math_mesh_boolean), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_MESH_TRIANGLE_EDGES, "math_mesh_triangle_edges", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_mesh_triangle_edges", FPTR(fn_math_mesh_triangle_edges), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_MESH_POLYGON_NORMALS, "math_mesh_polygon_normals", 1, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_mesh_polygon_normals", FPTR(fn_math_mesh_polygon_normals), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_MESH_TRIANGLE_DRAW, "math_mesh_triangle_draw", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_mesh_triangle_draw", FPTR(fn_math_mesh_triangle_draw), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_MESH_TRIANGLE_RAY, "math_mesh_triangle_ray", 4, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_mesh_triangle_ray", FPTR(fn_math_mesh_triangle_ray), NULL, NULL, false, 0,
     false, NULL, true},

    {SYSFUNC_NURBS, "math_nurbs", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_nurbs", FPTR(fn_math_nurbs), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_MESH_TESSELLATE, "math_mesh_tessellate", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_mesh_tessellate", FPTR(fn_math_mesh_tessellate), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_ORIENT2D, "math_orient2d", 3, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_orient2d", FPTR(fn_math_orient2d), NULL, NULL, false, 0,
     false, &TYPE_INT, true},

    {SYSFUNC_ORIENT3D, "math_orient3d", 4, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_orient3d", FPTR(fn_math_orient3d), NULL, NULL, false, 0,
     false, &TYPE_INT, true},

    {SYSFUNC_INCIRCLE, "math_incircle", 4, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_incircle", FPTR(fn_math_incircle), NULL, NULL, false, 0,
     false, &TYPE_INT, true},

    {SYSFUNC_WFC, "math_wfc", 4, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_wfc", FPTR(fn_math_wfc), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_HYDRAULIC, "math_hydraulic", 4, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_hydraulic", FPTR(fn_math_hydraulic), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_DELAUNAY, "math_delaunay", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_delaunay", FPTR(fn_math_delaunay), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_RNG_KEYS, "math_rng_keys", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_rng_keys", FPTR(fn_math_rng_keys), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_RNG_UNIFORM, "math_rng_uniform", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_rng_uniform", FPTR(fn_math_rng_uniform), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_TRANSFORM_BUFFER, "math_transform_buffer", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_transform_buffer", FPTR(fn_math_transform_buffer), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_POLYGON_DISTANCES, "math_polygon_distances", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_polygon_distances", FPTR(fn_math_polygon_distances), NULL, NULL, false, 0,
     false, &TYPE_ARRAY, true},

    {SYSFUNC_SQRT, "math_sqrt", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_sqrt", FPTR(fn_math_sqrt), "sqrt", NPTR(sqrt), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_LOG, "math_log", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_log", FPTR(fn_math_log), "log", NPTR(log), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_LOG10, "math_log10", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_log10", FPTR(fn_math_log10), "log10", NPTR(log10), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_EXP, "math_exp", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_exp", FPTR(fn_math_exp), "exp", NPTR(exp), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_SIN, "math_sin", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_sin", FPTR(fn_math_sin), "sin", NPTR(sin), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_COS, "math_cos", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_cos", FPTR(fn_math_cos), "cos", NPTR(cos), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_TAN, "math_tan", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_tan", FPTR(fn_math_tan), "tan", NPTR(tan), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    // inverse trigonometric
    {SYSFUNC_ASIN, "math_asin", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_asin", FPTR(fn_math_asin), "asin", NPTR(asin), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_ACOS, "math_acos", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_acos", FPTR(fn_math_acos), "acos", NPTR(acos), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_ATAN, "math_atan", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_atan", FPTR(fn_math_atan), "atan", NPTR(atan), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_ATAN2, "math_atan2", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_atan2", FPTR(fn_math_atan2), "atan2", NPTR(atan2), true, 2,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    // hyperbolic
    {SYSFUNC_SINH, "math_sinh", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_sinh", FPTR(fn_math_sinh), "sinh", NPTR(sinh), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_COSH, "math_cosh", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_cosh", FPTR(fn_math_cosh), "cosh", NPTR(cosh), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_TANH, "math_tanh", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_tanh", FPTR(fn_math_tanh), "tanh", NPTR(tanh), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    // inverse hyperbolic
    {SYSFUNC_ASINH, "math_asinh", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_asinh", FPTR(fn_math_asinh), "asinh", NPTR(asinh), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_ACOSH, "math_acosh", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_acosh", FPTR(fn_math_acosh), "acosh", NPTR(acosh), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_ATANH, "math_atanh", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_atanh", FPTR(fn_math_atanh), "atanh", NPTR(atanh), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    // exponential/logarithmic variants
    {SYSFUNC_EXP2, "math_exp2", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_exp2", FPTR(fn_math_exp2), "exp2", NPTR(exp2), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_EXPM1, "math_expm1", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_expm1", FPTR(fn_math_expm1), "expm1", NPTR(expm1), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_LOG2, "math_log2", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_log2", FPTR(fn_math_log2), "log2", NPTR(log2), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    // power/root
    {SYSFUNC_POW_MATH, "math_pow", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_pow", FPTR(fn_math_pow), NULL, NULL, false, 0},

    {SYSFUNC_CBRT, "math_cbrt", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_cbrt", FPTR(fn_math_cbrt), "cbrt", NPTR(cbrt), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_HYPOT, "math_hypot", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_hypot", FPTR(fn_math_hypot), "hypot", NPTR(hypot), true, 2,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    {SYSFUNC_LOG1P, "math_log1p", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_log1p", FPTR(fn_math_log1p), "log1p", NPTR(log1p), true, 1,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_REAL_TO_FLOAT},

    // random number generation (pure functional, SplitMix64)
    {SYSFUNC_RANDOM, "math_random", 1, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_random", FPTR(fn_math_random), NULL, NULL, false, 0},

    // ========================================================================
    // Vector manipulation functions — method-eligible on collections
    // ========================================================================
    {SYSFUNC_REVERSE, "reverse", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_reverse", FPTR(fn_reverse), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_COLLECTION_TRANSFORM_ARGUMENT},

    {SYSFUNC_SORT, "sort", 1, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_sort1", FPTR(fn_sort1), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_COLLECTION_TRANSFORM_ARGUMENT},

    // LR07-18: an invalid operand returns an error, so a call types `T | error` and stays boxed (S7.8.1)
    {SYSFUNC_SORT2, "sort", 2, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_sort2", FPTR(fn_sort2), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ true,
     /* result */ SYS_RESULT_COLLECTION_TRANSFORM_ARGUMENT},

    {SYSFUNC_UNIQUE, "unique", 1, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_unique", FPTR(fn_unique), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ false,
     /* result */ SYS_RESULT_COLLECTION_TRANSFORM_ARGUMENT},

    // S10.1.1v2: the value set functions that took over container `| & !`;
    // text keeps its kind, anything else yields an array (open result type)
    {SYSFUNC_UNIQUE2, "unique", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_unique2", FPTR(fn_unique2), NULL, NULL, false, 0},
    {SYSFUNC_UNIQUE3, "unique", 3, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_unique3", FPTR(fn_unique3), NULL, NULL, false, 0},
    {SYSFUNC_UNIQUE4, "unique", 4, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_unique4", FPTR(fn_unique4), NULL, NULL, false, 0},
    {SYSFUNC_INTERSECT2, "intersect", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_intersect2", FPTR(fn_intersect2), NULL, NULL, false, 0},
    {SYSFUNC_INTERSECT3, "intersect", 3, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_intersect3", FPTR(fn_intersect3), NULL, NULL, false, 0},
    {SYSFUNC_INTERSECT4, "intersect", 4, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_intersect4", FPTR(fn_intersect4), NULL, NULL, false, 0},
    {SYSFUNC_EXCEPT, "except", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_except", FPTR(fn_except), NULL, NULL, false, 0},

    // S7.10.7: invalid inputs return null; error operands keep their error lane.
    {SYSFUNC_TAKE, "take", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_take", FPTR(fn_take), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ true,
     /* result */ TOTAL_QUERY_RESULT(SYS_RESULT_COLLECTION_TRANSFORM_ARGUMENT)},

    // S7.10.7: invalid inputs return null; error operands keep their error lane.
    {SYSFUNC_DROP, "drop", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_drop", FPTR(fn_drop), NULL, NULL, false, 0,
     /* is_async */ false, /* success */ NULL, /* may_error */ true,
     /* result */ TOTAL_QUERY_RESULT(SYS_RESULT_COLLECTION_TRANSFORM_ARGUMENT)},

    {SYSFUNC_ZIP, "zip", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_zip", FPTR(fn_zip), NULL, NULL, false, 0},

    {SYSFUNC_RANGE3, "range", 3, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_range3", FPTR(fn_range3), NULL, NULL, false, 0},

    {SYSFUNC_QUANTILE, "math_quantile", 2, &TYPE_ANY, false, true, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_quantile2", FPTR(fn_math_quantile2), NULL, NULL, false, 0},

    {SYSFUNC_QUANTILE3, "math_quantile", 3, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_math_quantile3", FPTR(fn_math_quantile3), NULL, NULL, false, 0},

    {SYSFUNC_REDUCE, "reduce", 2, &TYPE_ANY, false, false, true, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_reduce", FPTR(fn_reduce), NULL, NULL, false, 0},

    // ========================================================================
    // Parse string functions — overloaded with arg count
    // ========================================================================
    {SYSFUNC_PARSE1, "parse", 1, &TYPE_ANY, false, true, true, LMD_TYPE_STRING, true,
     C_RET_ITEM, NULL, "fn_parse1", FPTR(fn_parse1), NULL, NULL, false, 0},

    {SYSFUNC_PARSE2, "parse", 2, &TYPE_ANY, false, true, true, LMD_TYPE_STRING, true,
     C_RET_ITEM, NULL, "fn_parse2", FPTR(fn_parse2), NULL, NULL, false, 0},

    {SYSFUNC_PARSE3, "parse", 3, &TYPE_ANY, false, true, true, LMD_TYPE_STRING, true,
     C_RET_ITEM, NULL, "fn_parse3", FPTR(fn_parse3), NULL, NULL, false, 0},

    {SYSFUNC_PARSE_HTML_FRAGMENT, "parse_html_fragment", 1, &TYPE_ANY, false, true, true, LMD_TYPE_STRING, false,
        C_RET_ITEM, NULL, "fn_parse_html_fragment1", FPTR(fn_parse_html_fragment1), NULL, NULL, false, 0,
        false, &TYPE_ANY, true},

    // ========================================================================
    // Variadic parameter access — not method-eligible
    // ========================================================================
    {SYSFUNC_VARG0, "varg", 0, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_varg0", FPTR(fn_varg0), NULL, NULL, false, 0},

    {SYSFUNC_VARG1, "varg", 1, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_varg1", FPTR(fn_varg1), NULL, NULL, false, 0},

    {SYSFUNC_TO_PROMISE, "toPromise", 1, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_to_promise", PROFILE_JS_FPTR(fn_to_promise), NULL, NULL, false, 0},

    // ========================================================================
    // Procedural functions — not method-eligible (side effects)
    // ========================================================================
    {SYSPROC_NOW, "now", 0, &TYPE_DTIME, true, false, false, LMD_TYPE_ANY, false,
     C_RET_DTIME, NULL, "pn_now", PROFILE_AMBIENT_PROVIDERS_FPTR(pn_now), NULL, NULL, false, 0},

    {SYSPROC_TODAY, "today", 0, &TYPE_DTIME, true, false, false, LMD_TYPE_ANY, false,
     C_RET_DTIME, NULL, "pn_today", PROFILE_AMBIENT_PROVIDERS_FPTR(pn_today), NULL, NULL, false, 0},

    {SYSPROC_PRINT, "print", -1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "pn_print", FPTR(pn_print), NULL, NULL, false, 0},

    {SYSPROC_CLOCK, "clock", 0, &TYPE_FLOAT, true, false, false, LMD_TYPE_ANY, false,
     C_RET_DOUBLE, NULL, "pn_clock", PROFILE_AMBIENT_PROVIDERS_FPTR(pn_clock), NULL, NULL, false, 0},

    // `start` uses ordinary call grammar but remains a compiler intrinsic so
    // structured ownership and capture checks stay visible in AstStartNode.
    {SYSPROC_START, "start", -1, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "pn_start", NULL, NULL, NULL, false, 0, false},

    {SYSPROC_SEND, "send", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_send", PROFILE_TASKS_FPTR(pn_send), NULL, NULL, false, 0, false},

    {SYSPROC_RECEIVE, "receive", 0, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_receive", PROFILE_TASKS_FPTR(pn_receive), NULL, NULL, false, 0, true},

    {SYSPROC_WAIT, "wait", 1, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_wait1", PROFILE_TASKS_FPTR(pn_wait1), NULL, NULL, false, 0, true},

    {SYSPROC_WAIT, "wait", 2, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_wait2", PROFILE_TASKS_FPTR(pn_wait2), NULL, NULL, false, 0, true},

    {SYSPROC_SELECT, "select", -1, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_select", NULL, NULL, NULL, false, 0, true},

    {SYSPROC_SLEEP, "sleep", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_sleep", PROFILE_TASKS_FPTR(pn_sleep), NULL, NULL, false, 0, true},

    {SYSPROC_SELF, "self", 0, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "pn_self", PROFILE_TASKS_FPTR(pn_self), NULL, NULL, false, 0, false},

    {SYSPROC_CANCEL, "cancel", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "pn_cancel", PROFILE_TASKS_FPTR(pn_cancel), NULL, NULL, false, 0, false},

    // fetch parks the task while the transfer runs on the thread pool (AR-E1)
    {SYSPROC_FETCH, "fetch", 2, &TYPE_MAP, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_fetch", PROFILE_NETWORK_FPTR(pn_fetch), NULL, NULL, false, 0, true},

    {SYSPROC_OUTPUT2, "output", 2, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_output2", PROFILE_FILE_IO_FPTR(pn_output2), NULL, NULL, false, 0},

    {SYSPROC_OUTPUT3, "output", 3, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_output3", PROFILE_FILE_IO_FPTR(pn_output3), NULL, NULL, false, 0},

    {SYSPROC_CMD1, "cmd", 1, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_cmd1", PROFILE_FILE_IO_FPTR(pn_cmd1), NULL, NULL, false, 0},

    {SYSPROC_CMD, "cmd", 2, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_cmd2", PROFILE_FILE_IO_FPTR(pn_cmd2), NULL, NULL, false, 0},

    // ========================================================================
    // IO module procedures — all can_raise=true for I/O errors
    // ========================================================================
    {SYSPROC_IO_COPY, "io_copy", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_copy", PROFILE_FILE_IO_FPTR(pn_io_copy), NULL, NULL, false, 0, true},

    {SYSPROC_IO_READ, "io_read", 1, &TYPE_STRING, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_read", PROFILE_FILE_IO_FPTR(pn_io_read), NULL, NULL, false, 0, true},
#if !defined(LAMBDA_NO_FILE_IO) && !defined(LAMBDA_NO_TASKS)
    {SYSPROC_SHELL_START, "io_shell_start", 5, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_shell_start", FPTR(pn_shell_start), NULL, NULL, false, 0, true},
    {SYSPROC_SHELL_STDIN, "io_shell_stdin", 0, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_shell_stdin", FPTR(pn_shell_stdin), NULL, NULL, false, 0, true},
#endif
    {SYSPROC_IO_EXEC, "io_exec", 2, &TYPE_MAP, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_exec2", PROFILE_FILE_IO_FPTR(pn_io_exec2), NULL, NULL, false, 0, true},
    {SYSPROC_IO_EXEC, "io_exec", 3, &TYPE_MAP, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_exec3", PROFILE_FILE_IO_FPTR(pn_io_exec3), NULL, NULL, false, 0, true},

    {SYSPROC_IO_MOVE, "io_move", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_move", PROFILE_FILE_IO_FPTR(pn_io_move), NULL, NULL, false, 0},

    {SYSPROC_IO_DELETE, "io_delete", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_delete", PROFILE_FILE_IO_FPTR(pn_io_delete), NULL, NULL, false, 0},

    {SYSPROC_IO_MKDIR, "io_mkdir", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_mkdir", PROFILE_FILE_IO_FPTR(pn_io_mkdir), NULL, NULL, false, 0},

    {SYSPROC_IO_CREATE_FILE, "io_create_file", 2, &TYPE_INT, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_create_file", PROFILE_FILE_IO_FPTR(pn_io_create_file), NULL, NULL, false, 0},

    {SYSPROC_IO_TOUCH, "io_touch", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_touch", PROFILE_FILE_IO_FPTR(pn_io_touch), NULL, NULL, false, 0},

    {SYSPROC_IO_SYMLINK, "io_symlink", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_symlink", PROFILE_FILE_IO_FPTR(pn_io_symlink), NULL, NULL, false, 0},

    {SYSPROC_IO_CHMOD, "io_chmod", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_chmod", PROFILE_FILE_IO_FPTR(pn_io_chmod), NULL, NULL, false, 0},

    {SYSPROC_IO_RENAME, "io_rename", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rename", PROFILE_FILE_IO_FPTR(pn_io_rename), NULL, NULL, false, 0},

    {SYSPROC_IO_FETCH, "io_fetch", 1, &TYPE_MAP, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_fetch1", PROFILE_NETWORK_FPTR(pn_io_fetch1), NULL, NULL, false, 0, true},

    {SYSPROC_IO_FETCH, "io_fetch", 2, &TYPE_MAP, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_fetch2", PROFILE_NETWORK_FPTR(pn_io_fetch2), NULL, NULL, false, 0, true},

    // lambda.io.mail (D9.3.4): reached only through `import mail: lambda.io.mail`,
    // whose members resolve to these io_mail_* rows; every call may park
    {SYSPROC_IO_MAIL_OPEN, "io_mail_open", 2, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_mail_open", PROFILE_NETWORK_FPTR(pn_io_mail_open), NULL, NULL, false, 0, true},
    {SYSPROC_IO_MAIL_COMMAND, "io_mail_command", 2, &TYPE_MAP, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_mail_command2", PROFILE_NETWORK_FPTR(pn_io_mail_command2), NULL, NULL, false, 0, true},
    {SYSPROC_IO_MAIL_COMMAND, "io_mail_command", 3, &TYPE_MAP, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_mail_command3", PROFILE_NETWORK_FPTR(pn_io_mail_command3), NULL, NULL, false, 0, true},
    {SYSPROC_IO_MAIL_COMMAND, "io_mail_command", 4, &TYPE_MAP, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_mail_command4", PROFILE_NETWORK_FPTR(pn_io_mail_command4), NULL, NULL, false, 0, true},
    {SYSPROC_IO_MAIL_IDLE, "io_mail_idle", 2, (Type*)&TYPE_ARRAY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_mail_idle", PROFILE_NETWORK_FPTR(pn_io_mail_idle), NULL, NULL, false, 0, true},
    {SYSPROC_IO_MAIL_SEND, "io_mail_send", 3, (Type*)&TYPE_ARRAY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_mail_send", PROFILE_NETWORK_FPTR(pn_io_mail_send), NULL, NULL, false, 0, true},

    // lambda.io.secret (D9.3.4): the OS secret store, reached only through
    // `import secret: lambda.io.secret`; every call parks while the OS answers
    {SYSPROC_IO_SECRET_GET, "io_secret_get", 2, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_secret_get", PROFILE_SECRET_FPTR(pn_io_secret_get), NULL, NULL, false, 0, true},
    {SYSPROC_IO_SECRET_SET, "io_secret_set", 3, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_secret_set", PROFILE_SECRET_FPTR(pn_io_secret_set), NULL, NULL, false, 0, true},
    {SYSPROC_IO_SECRET_DELETE, "io_secret_delete", 2, &TYPE_BOOL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_secret_delete", PROFILE_SECRET_FPTR(pn_io_secret_delete), NULL, NULL, false, 0, true},

    // One-statement SQLite calls autocommit outside an open transaction (S12.4.4v4).
    {SYSPROC_IO_SQLITE_DATABASE, "io_sqlite_database", 1, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_sqlite_database", PROFILE_SQLITE_FPTR(pn_io_sqlite_database), NULL, NULL, false, 0, false},
    {SYSPROC_IO_SQLITE_EXISTING, "io_sqlite_existing", 1, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_sqlite_existing", PROFILE_SQLITE_FPTR(pn_io_sqlite_existing), NULL, NULL, false, 0, false},
    {SYSPROC_IO_SQLITE_CREATE, "io_sqlite_create", 1, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_sqlite_create", PROFILE_SQLITE_FPTR(pn_io_sqlite_create), NULL, NULL, false, 0, false},
    {SYSPROC_IO_SQLITE_CLONE, "io_sqlite_clone", 2, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_sqlite_clone", PROFILE_SQLITE_FPTR(pn_io_sqlite_clone), NULL, NULL, false, 0, false},
    {SYSPROC_IO_SQLITE_PREIMAGE, "io_sqlite_preimage", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_sqlite_preimage", PROFILE_SQLITE_FPTR(pn_io_sqlite_preimage), NULL, NULL, false, 0, false},
    {SYSPROC_IO_SQLITE_SNAPSHOT_DIGEST, "io_sqlite_snapshot_digest", 1, &TYPE_BINARY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_sqlite_snapshot_digest", PROFILE_SQLITE_FPTR(pn_io_sqlite_snapshot_digest), NULL, NULL, false, 0, false},
    {SYSPROC_IO_SQLITE_EXECUTE, "io_sqlite_execute", 2, &TYPE_NULL, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_sqlite_execute2", PROFILE_SQLITE_FPTR(pn_io_sqlite_execute2), NULL, NULL, false, 0, true},
    {SYSPROC_IO_SQLITE_EXECUTE, "io_sqlite_execute", 3, &TYPE_NULL, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_sqlite_execute3", PROFILE_SQLITE_FPTR(pn_io_sqlite_execute3), NULL, NULL, false, 0, true},
    {SYSPROC_IO_SQLITE_QUERY, "io_sqlite_query", 2, &TYPE_ARRAY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_sqlite_query2", PROFILE_SQLITE_FPTR(pn_io_sqlite_query2), NULL, NULL, false, 0, true},
    {SYSPROC_IO_SQLITE_QUERY, "io_sqlite_query", 3, &TYPE_ARRAY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_sqlite_query3", PROFILE_SQLITE_FPTR(pn_io_sqlite_query3), NULL, NULL, false, 0, true},

    // Read-only task-owned sessions share the SQLite profile's runtime needs.
    {SYSPROC_IO_RDB_DATABASE, "io_rdb_database", 2, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_database", PROFILE_SQLITE_FPTR(pn_io_rdb_database), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_SCHEMA, "io_rdb_schema", 1, &TYPE_ARRAY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_schema", PROFILE_SQLITE_FPTR(pn_io_rdb_schema), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_DETAILS, "io_rdb_details", 1, &TYPE_ARRAY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_details", PROFILE_SQLITE_FPTR(pn_io_rdb_details), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_EXECUTE, "io_rdb_execute", 2, &TYPE_NULL, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_execute2", PROFILE_SQLITE_FPTR(pn_io_rdb_execute2), NULL, NULL, false, 0, true},
    {SYSPROC_IO_RDB_EXECUTE, "io_rdb_execute", 3, &TYPE_NULL, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_execute3", PROFILE_SQLITE_FPTR(pn_io_rdb_execute3), NULL, NULL, false, 0, true},
    {SYSPROC_IO_RDB_FETCH, "io_rdb_fetch", 2, &TYPE_ARRAY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_fetch", PROFILE_SQLITE_FPTR(pn_io_rdb_fetch), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_FINISH, "io_rdb_finish", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_finish", PROFILE_SQLITE_FPTR(pn_io_rdb_finish), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_SPOOL_BEGIN, "io_rdb_spool_begin", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_spool_begin", PROFILE_SQLITE_FPTR(pn_io_rdb_spool_begin), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_SPOOL_READ, "io_rdb_spool_read", 3, &TYPE_ARRAY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_spool_read", PROFILE_SQLITE_FPTR(pn_io_rdb_spool_read), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_SPOOL_CLOSE, "io_rdb_spool_close", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_spool_close", PROFILE_SQLITE_FPTR(pn_io_rdb_spool_close), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_SPOOL_SEAL, "io_rdb_spool_seal", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_spool_seal", PROFILE_SQLITE_FPTR(pn_io_rdb_spool_seal), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_EXPORT_BEGIN, "io_rdb_export_begin", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_export_begin", PROFILE_SQLITE_FPTR(pn_io_rdb_export_begin), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_EXPORT_WRITE, "io_rdb_export_write", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_export_write", PROFILE_SQLITE_FPTR(pn_io_rdb_export_write), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_EXPORT_COMMIT, "io_rdb_export_commit", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_export_commit", PROFILE_SQLITE_FPTR(pn_io_rdb_export_commit), NULL, NULL, false, 0, false},
    {SYSPROC_IO_RDB_EXPORT_ABORT, "io_rdb_export_abort", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rdb_export_abort", PROFILE_SQLITE_FPTR(pn_io_rdb_export_abort), NULL, NULL, false, 0, false},

    // lambda.io.loopback (D9.3.4): one browser request on 127.0.0.1, reached
    // only through `import loopback: lambda.io.loopback`; accept parks the task
    {SYSPROC_IO_LOOPBACK_LISTEN, "io_loopback_listen", 0, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_loopback_listen", PROFILE_NETWORK_FPTR(pn_io_loopback_listen), NULL, NULL, false, 0, true},
    {SYSPROC_IO_LOOPBACK_ACCEPT, "io_loopback_accept", 3, &TYPE_MAP, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_loopback_accept", PROFILE_NETWORK_FPTR(pn_io_loopback_accept), NULL, NULL, false, 0, true},

    {SYSPROC_IO_RTC_CAPABILITIES, "io_rtc_capabilities", 0, &TYPE_MAP, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rtc_capabilities", PROFILE_NETWORK_FPTR(pn_io_rtc_capabilities), NULL, NULL, false, 0, true},
    {SYSPROC_IO_RTC_CREATE, "io_rtc_create", 1, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rtc_create", PROFILE_NETWORK_FPTR(pn_io_rtc_create), NULL, NULL, false, 0, true},
    {SYSPROC_IO_RTC_DESCRIPTION, "io_rtc_description", 3, &TYPE_STRING, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rtc_description", PROFILE_NETWORK_FPTR(pn_io_rtc_description), NULL, NULL, false, 0, true},
    {SYSPROC_IO_RTC_REMOTE, "io_rtc_remote", 3, &TYPE_BOOL, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rtc_remote", PROFILE_NETWORK_FPTR(pn_io_rtc_remote), NULL, NULL, false, 0, true},
    {SYSPROC_IO_RTC_SEND, "io_rtc_send", 2, &TYPE_NULL, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rtc_send", PROFILE_NETWORK_FPTR(pn_io_rtc_send), NULL, NULL, false, 0, true},
    {SYSPROC_IO_RTC_RECEIVE, "io_rtc_receive", 2, &TYPE_MAP, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rtc_receive", PROFILE_NETWORK_FPTR(pn_io_rtc_receive), NULL, NULL, false, 0, true},
    {SYSPROC_IO_RTC_CLOSE, "io_rtc_close", 1, &TYPE_NULL, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rtc_close", PROFILE_NETWORK_FPTR(pn_io_rtc_close), NULL, NULL, false, 0, true},
    {SYSPROC_IO_DISCOVERY_ADVERTISE, "io_discovery_advertise", 2, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_discovery_advertise", PROFILE_NETWORK_FPTR(pn_io_discovery_advertise), NULL, NULL, false, 0, true},
    {SYSPROC_IO_DISCOVERY_BROWSE, "io_discovery_browse", 1, &TYPE_ARRAY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_discovery_browse", PROFILE_NETWORK_FPTR(pn_io_discovery_browse), NULL, NULL, false, 0, true},
    {SYSPROC_IO_DISCOVERY_BROWSE, "io_discovery_browse", 2, &TYPE_ARRAY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_discovery_browse2", PROFILE_NETWORK_FPTR(pn_io_discovery_browse2), NULL, NULL, false, 0, true},

    {SYSPROC_IO_DISCOVERY_CLOSE, "io_discovery_close", 1, &TYPE_NULL, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rtc_close", PROFILE_NETWORK_FPTR(pn_io_rtc_close), NULL, NULL, false, 0, true},
    {SYSPROC_IO_RTC_STATUS, "io_rtc_status", 1, &TYPE_MAP, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_rtc_status", PROFILE_NETWORK_FPTR(pn_io_rtc_status), NULL, NULL, false, 0, true},

    // task-aware WS/WSS IO, imported only as lambda.io.websocket (D9.3.4).
    {SYSPROC_IO_WEBSOCKET_OPEN, "io_websocket_open", 1, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_open1", PROFILE_NETWORK_FPTR(pn_io_websocket_open1), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_OPEN, "io_websocket_open", 2, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_open2", PROFILE_NETWORK_FPTR(pn_io_websocket_open2), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_SEND, "io_websocket_send", 2, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_send", PROFILE_NETWORK_FPTR(pn_io_websocket_send), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_RECEIVE, "io_websocket_receive", 1, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_receive1", PROFILE_NETWORK_FPTR(pn_io_websocket_receive1), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_RECEIVE, "io_websocket_receive", 2, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_receive2", PROFILE_NETWORK_FPTR(pn_io_websocket_receive2), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_CLOSE, "io_websocket_close", 1, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_close", PROFILE_NETWORK_FPTR(pn_io_websocket_close), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_CLOSE, "io_websocket_close", 2, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_close2", PROFILE_NETWORK_FPTR(pn_io_websocket_close2), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_CLOSE, "io_websocket_close", 3, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_close3", PROFILE_NETWORK_FPTR(pn_io_websocket_close3), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_LISTEN, "io_websocket_listen", 1, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_listen", PROFILE_NETWORK_FPTR(pn_io_websocket_listen), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_LISTEN, "io_websocket_listen", 2, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_listen2", PROFILE_NETWORK_FPTR(pn_io_websocket_listen2), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_ACCEPT, "io_websocket_accept", 1, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_accept1", PROFILE_NETWORK_FPTR(pn_io_websocket_accept1), NULL, NULL, false, 0, true},
    {SYSPROC_IO_WEBSOCKET_ACCEPT, "io_websocket_accept", 2, &TYPE_ANY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_websocket_accept2", PROFILE_NETWORK_FPTR(pn_io_websocket_accept2), NULL, NULL, false, 0, true},

    // io.grep(source, pattern, options?) - line-oriented search over files
    // with lib/grep; a procedure since files change (GRP26, S12.1.1v2)
    {SYSPROC_IO_GREP, "io_grep", 2, (Type*)&TYPE_ARRAY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_grep2", PROFILE_SEARCH_IO_FPTR(pn_io_grep2), NULL, NULL, false, 0},

    {SYSPROC_IO_GREP, "io_grep", 3, (Type*)&TYPE_ARRAY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_grep3", PROFILE_SEARCH_IO_FPTR(pn_io_grep3), NULL, NULL, false, 0},

    // io.text_search(source, query, options?) - ranked full-text search over files
    // with lib/fts; a procedure since files change (FTX11, S12.1.1v2)
    {SYSPROC_IO_TEXT_SEARCH, "io_text_search", 2, (Type*)&TYPE_ARRAY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_text_search2", PROFILE_SEARCH_IO_FPTR(pn_io_text_search2), NULL, NULL, false, 0},

    {SYSPROC_IO_TEXT_SEARCH, "io_text_search", 3, (Type*)&TYPE_ARRAY, true, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_text_search3", PROFILE_SEARCH_IO_FPTR(pn_io_text_search3), NULL, NULL, false, 0},

    {SYSPROC_MCP_REQUEST, "mcp_request", 3, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_mcp_request", PROFILE_NETWORK_FPTR(pn_mcp_request), NULL, NULL, false, 0},
    {SYSPROC_MCP_CALL_TOOL, "mcp_call_tool", 3, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_mcp_call_tool", PROFILE_NETWORK_FPTR(pn_mcp_call_tool), NULL, NULL, false, 0},

    // io.http module
    {SYSPROC_IO_HTTP_CREATE_SERVER, "io_http_create_server", 1, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_http_create_server", PROFILE_NETWORK_FPTR(pn_io_http_create_server), NULL, NULL, false, 0},

    {SYSPROC_IO_HTTP_LISTEN, "io_http_listen", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_http_listen", PROFILE_NETWORK_FPTR(pn_io_http_listen), NULL, NULL, false, 0},

    {SYSPROC_IO_HTTP_ROUTE, "io_http_route", 4, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_http_route", PROFILE_NETWORK_FPTR(pn_io_http_route), NULL, NULL, false, 0},

    {SYSPROC_IO_HTTP_USE, "io_http_use", 2, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_http_use", PROFILE_NETWORK_FPTR(pn_io_http_use), NULL, NULL, false, 0},

    {SYSPROC_IO_HTTP_STATIC, "io_http_static", 3, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_http_static", PROFILE_NETWORK_FPTR(pn_io_http_static), NULL, NULL, false, 0},

    {SYSPROC_IO_HTTP_STOP, "io_http_stop", 1, &TYPE_NULL, true, false, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "pn_io_http_stop", PROFILE_NETWORK_FPTR(pn_io_http_stop), NULL, NULL, false, 0},

    {SYSFUNC_EXISTS, "exists", 1, &TYPE_BOOL, false, false, false, LMD_TYPE_ANY, false,
     C_RET_BOOL, NULL, "fn_exists", PROFILE_FILE_IO_FPTR(fn_exists), NULL, NULL, false, 0},

    // PTH76: `temp` creates or opens an in-memory document, pn-family because
    // installing a document is an effect on the evaluation's context. The
    // one-argument form is TOTAL -- it returns the existing head, creating an
    // empty document when there is none -- so only the creating form can raise.
    {SYSFUNC_TEMP1, "temp", 1, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_temp1", FPTR(fn_temp1), NULL, NULL, false, 0},

    {SYSFUNC_TEMP2, "temp", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, true,
     C_RET_ITEM, NULL, "fn_temp2", FPTR(fn_temp2), NULL, NULL, false, 0},

    // ========================================================================
    // Bitwise functions — operate on integers, not method-eligible
    // ========================================================================
    // Bitwise ops preserve their operand's integer type (i8->i8, int->int,
    // i64->i64) via lambda_numeric_classify and the fn_*_item runtime
    // classifier, so no single static type describes them. `int` was a lie for
    // i64/sized operands and would let callers trust a lane the value is not in.
    {SYSFUNC_BAND, "band", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_band_item", FPTR(fn_band_item), NULL, NULL, false, 0},

    {SYSFUNC_BOR, "bor", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_bor_item", FPTR(fn_bor_item), NULL, NULL, false, 0},

    {SYSFUNC_BXOR, "bxor", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_bxor_item", FPTR(fn_bxor_item), NULL, NULL, false, 0},

    {SYSFUNC_BNOT, "bnot", 1, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_bnot_item", FPTR(fn_bnot_item), NULL, NULL, false, 0},

    {SYSFUNC_SHL, "shl", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_shl_item", FPTR(fn_shl_item), NULL, NULL, false, 0},

    {SYSFUNC_SHR, "shr", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_shr_item", FPTR(fn_shr_item), NULL, NULL, false, 0},

    {SYSFUNC_USHR, "ushr", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_ushr_item", FPTR(fn_ushr_item), NULL, NULL, false, 0},

    // ========================================================================
    // VMap functions — handled by special transpiler paths
    // ========================================================================
    {SYSFUNC_VMAP_NEW, "map", 0, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "vmap_new", NULL, NULL, NULL, false, 0},

    {SYSFUNC_VMAP_NEW, "map", 1, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "vmap_from_array", NULL, NULL, NULL, false, 0},

    {SYSPROC_VMAP_SET, "set", 3, &TYPE_NULL, true, true, true, LMD_TYPE_VMAP, false,
     C_RET_ITEM, NULL, "pn_set3", NULL, NULL, NULL, false, 0},  // transpiler special case

    // ========================================================================
    // Replace-in-file procedures (sed-like) — NOT YET IMPLEMENTED
    // Commented out: same key ("replace", 3) as SYSFUNC_REPLACE above.
    // Needs first_param_type-based disambiguation in build_ast before enabling.
    // ========================================================================
    // {SYSPROC_REPLACE_FILE, "replace", 3, &TYPE_NULL, true, true, false, LMD_TYPE_PATH, true,
    //  C_RET_ITEM, NULL, "pn_replace_file3", NULL, NULL, NULL, false, 0},
    // {SYSPROC_REPLACE_FILE4, "replace", 4, &TYPE_NULL, true, true, false, LMD_TYPE_PATH, true,
    //  C_RET_ITEM, NULL, "pn_replace_file4", NULL, NULL, NULL, false, 0},

    // ========================================================================
    // S12.3.4 dynamic application. Two rows, one surface name: the AST builder
    // picks fn_ or pn_ by ENCLOSING colour, which fixes the error convention.
    // is_proc marks only the pn row, so an fn context resolves the fn row.
    {SYSFUNC_CALL, "call", 2, &TYPE_ANY, false, true, false, LMD_TYPE_FUNC, false,
     C_RET_ITEM, NULL, "fn_apply_args", FPTR(fn_apply_args), NULL, NULL, false, 0},

    {SYSPROC_CALL, "call", 2, &TYPE_ANY, true, true, false, LMD_TYPE_FUNC, false,
     C_RET_ITEM, NULL, "pn_apply_args", FPTR(pn_apply_args), NULL, NULL, false, 0},

    // View/edit template apply
    // ========================================================================
    {SYSFUNC_APPLY1, "apply", 1, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_apply1", FPTR(fn_apply1), NULL, NULL, false, 0},

    {SYSFUNC_APPLY2, "apply", 2, &TYPE_ANY, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_apply2", FPTR(fn_apply2), NULL, NULL, false, 0},

    // ========================================================================
    // Edit bridge version control (reactive UI Phase 4)
    // ========================================================================
    {SYSFUNC_EDIT_UNDO, "undo", 0, &TYPE_BOOL, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_undo", PROFILE_EDIT_HISTORY_FPTR(fn_undo), NULL, NULL, false, 0},

    {SYSFUNC_EDIT_REDO, "redo", 0, &TYPE_BOOL, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_redo", PROFILE_EDIT_HISTORY_FPTR(fn_redo), NULL, NULL, false, 0},

    // `commit` is the Tier-3 transaction statement (PTH62), so the editor's
    // version-commit function carries the `edit_` prefix instead of sharing
    // the keyword's spelling (S1.7: one symbol, one concept).
    {SYSFUNC_EDIT_COMMIT, "edit_commit", 0, &TYPE_INT, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_edit_commit0", PROFILE_EDIT_HISTORY_FPTR(fn_edit_commit0), NULL, NULL, false, 0},

    {SYSFUNC_EDIT_COMMIT1, "edit_commit", 1, &TYPE_INT, false, true, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_edit_commit1", PROFILE_EDIT_HISTORY_FPTR(fn_edit_commit1), NULL, NULL, false, 0},

    // reactive UI: emit event to parent template handler
    {SYSPROC_EMIT, "emit", 2, &TYPE_ANY, true, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "pn_emit", PROFILE_EMIT_FPTR(pn_emit), NULL, NULL, false, 0},

    // PDF package: native content stream tokenizer for dense vector pages
    {SYSFUNC_PDF_PARSE_CONTENT_STREAM, "pdf_parse_content_stream", 1, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_pdf_parse_content_stream", PROFILE_PDF_FPTR(fn_pdf_parse_content_stream), NULL, NULL, false, 0},

    {SYSFUNC_PS_SCAN, "ps_scan", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_ps_scan", PROFILE_PDF_FPTR(fn_ps_scan), NULL, NULL, false, 0},
    {SYSFUNC_PS_READ, "ps_read", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_ps_read", PROFILE_PDF_FPTR(fn_ps_read), NULL, NULL, false, 0},
    {SYSFUNC_PS_PNG, "ps_png", 3, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_ps_png", PROFILE_PDF_FPTR(fn_ps_png), NULL, NULL, false, 0},

    // PDF package: bind page SVG roots to their parsed PDF object tree for image handle resolution
    {SYSFUNC_PDF_REGISTER_SVG_IMAGE_RESOLVER, "pdf_register_svg_image_resolver", 2, &TYPE_ANY, false, false, false, LMD_TYPE_ANY, false,
     C_RET_ITEM, NULL, "fn_pdf_register_svg_image_resolver", PROFILE_PDF_FPTR(fn_pdf_register_svg_image_resolver), NULL, NULL, false, 0},
};

// note: sizeof(sys_func_defs) may fail with incomplete type because the header
// declares extern SysFuncInfo sys_func_defs[]. Use a forward-declared count instead.
#define SYS_FUNC_DEF_COUNT (sizeof(sys_func_defs) / sizeof(SysFuncInfo))
const int sys_func_def_count = SYS_FUNC_DEF_COUNT;


// ============================================================================
#ifndef LAMBDA_NO_MIR
// JIT Runtime Imports: non-sys-func entries for MIR import resolution
// ============================================================================
// These are operators, runtime infrastructure, JS functions, etc. that the
// transpiler emits calls to but are not system functions (no AST metadata).
// Only needed for the main executable build (JIT compilation).

#ifndef LAMBDA_IO_STATIC_VALUES

// io.http module

// imported unary boxed constraint bridge
extern Item fn_call_boxed_1_into(void* fp, Item a, uint64_t* result_home);
extern Item fn_call_into(Function* fn, List* args, uint64_t* result_home);
extern Item fn_call_borrowed_span_into(Function* fn, Item* items, int64_t count, uint64_t* result_home);
extern Item fn_call1_into(Function* fn, Item a, uint64_t* result_home);
extern Item fn_call2_into(Function* fn, Item a, Item b, uint64_t* result_home);
extern Item fn_call3_into(Function* fn, Item a, Item b, Item c, uint64_t* result_home);
extern void lambda_function_mark_mir_context_abi(Function* fn);
extern void lambda_function_mark_lambda_boxed_function(Function* fn);
extern void lambda_function_mark_lambda_boxed_procedure(Function* fn);
extern void lambda_function_mark_mir_public_return_shape(Function* fn, uint32_t shape);
extern void* lambda_module_state_for_unit(void* runtime_context, uint32_t unit_id);
extern Item lambda_module_var_at(void* module_state, uint32_t slot);
extern Item lambda_active_module_var_at(uint32_t slot);
extern void lambda_active_module_var_store(uint32_t slot, Item item);
extern uint64_t lambda_active_module_name_id(uint32_t index);
extern Item lambda_active_module_name_item(uint32_t module_name_index,
                                           NameId direct_name_id);
extern Item lambda_name_id_to_item(NameId name_id);
extern uint64_t lambda_module_name_id_at(void* module_state, uint32_t index);
extern Item fn_member_by_id(Item item, NameId name_id);
extern uint64_t lambda_array_primitive_index(Item owner, int64_t index, int64_t elem_type);
extern void lambda_set_field_f64(struct ShapeEntry* field, void* slot, double number);
extern Function* lambda_system_function_ref(const SysFuncInfo* info, Type* signature);

// Property-kernel declarations live in C++ headers with the exact ABI typedefs;
// keep these C-registry prototypes local so the C import table does not create
// a second linkage declaration through js_runtime.h.
extern Item js_to_property_key(Item key);
extern uint64_t js_property_lane_for_canonical_key(Item key);

extern Item js_set(Item target, uint64_t lane, Item observable_key, Item value, Item receiver);
extern Item js_delete(Item target, uint64_t lane, Item observable_key);
extern Item js_has_property(Item target, uint64_t lane, Item observable_key);
extern Item js_reflect_get_with_receiver(Item target, Item key, Item receiver);

// Tune30 T30-3: the libm leaves the sys-func table reaches by native pointer
// (`math.sqrt` etc.). They allocate nothing, never re-enter generated code and
// keep no argument, so a call to one is not an allocation point: marking them
// MAY_GC made every call spill and reload the caller's roots and reload every
// cached array data pointer (D5.3.1) -- 25 instructions around nbody's `sqrt`.
// One list feeds both the import rows and the NO_GC audit below.
#define JIT_LIBM_LEAVES(X) \
    X(sqrt) X(cbrt) X(hypot) X(exp) X(exp2) X(expm1) \
    X(log) X(log2) X(log10) X(log1p) X(erf) X(erfc) \
    X(sin) X(cos) X(tan) X(asin) X(acos) X(atan) X(atan2) \
    X(sinh) X(cosh) X(tanh) X(asinh) X(acosh) X(atanh) \
    X(floor) X(ceil) X(round) X(trunc)
#define JIT_LIBM_IMPORT_ROW(name) {#name, FPTR(name), JIT_IMPORT_PURE_SCALAR},
#define JIT_LIBM_AUDIT_NAME(name) #name,

JitImport jit_runtime_imports[] = {
    // C library functions
    {"memset", FPTR(memset),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_NON_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR)}},
    {"memcpy", FPTR(memcpy),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_NON_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR)}},
    {"fmod", FPTR(fmod),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR)}},
    // float32 bit conversion helpers used by generated MIR code
    {"f32_to_bits", FPTR(f32_to_bits)},
    {"bits_to_f32", FPTR(bits_to_f32)},
    // stack overflow protection
    {"lambda_stack_overflow_error", FPTR(lambda_stack_overflow_error)},
    // This leaf samples only the native frame address against a context-bound
    // scalar limit; it cannot allocate, retain a value, or re-enter Lambda.
    {"lambda_stack_is_exhausted", FPTR(lambda_stack_is_exhausted),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED | JIT_IMPORT_PURE_SCALAR_CALL,
      JIT_EXCEPTION_PRESERVES, 0}},
    // LR07-7/LR08-3 root-honesty witness (emitted only under LAMBDA_ROOT_WITNESS).
    // The metadata is load-bearing, not decoration: an unannotated row defaults
    // to JIT_EFFECT_MAY_GC with JIT_VALUE_UNKNOWN arguments, which would make
    // the emitter publish every probed register into a root slot at the probe's
    // own call site -- the instrumentation would then root exactly the values it
    // exists to catch as unrooted, and would grow the frame after finalization.
    // The probe only reads a word and compares it against the GC zone, so it
    // allocates nothing, re-enters nothing, and none of its arguments are roots.
    {"lambda_jit_root_witness", FPTR(lambda_jit_root_witness),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(2, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(3, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(4, JIT_VALUE_RAW_NON_GC_POINTER)}},
    {"lambda_side_stack_ensure_for", FPTR(lambda_side_stack_ensure_for)},
    {"lambda_side_stack_ensure_tls", FPTR(lambda_side_stack_ensure_tls)},
    {"lambda_recovery_frame_begin_for", FPTR(lambda_recovery_frame_begin_for),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_RAW_NON_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR)}},
    {"lambda_recovery_frame_arm", FPTR(lambda_recovery_frame_arm)},
    {"lambda_recovery_frame_raise_fault", FPTR(lambda_recovery_frame_raise_fault)},
    {"lambda_recovery_frame_restore_landing", FPTR(lambda_recovery_frame_restore_landing)},
    {"lambda_recovery_frame_end", FPTR(lambda_recovery_frame_end)},
    {"lambda_recovery_frame_fault_item", FPTR(lambda_recovery_frame_fault_item)},
#if defined(__APPLE__) || defined(__linux__)
    // This is the platform primitive itself. The generated MIR activation
    // owns the setjmp call; a C wrapper would make a later longjmp undefined.
#if defined(__linux__)
    // glibc exposes sigsetjmp as a function-like macro; function-pointer
    // registration must name its underlying __sigsetjmp symbol directly.
    {"sigsetjmp", FPTR(__sigsetjmp),
#else
    {"sigsetjmp", FPTR(sigsetjmp),
#endif
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR)}},
#else
    // MinGW exposes setjmp as a macro that needs the caller frame, so it has
    // no address for FPTR to take; register its underlying primitive instead.
    {"setjmp", FPTR(_setjmp),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER)}},
#endif

    // ========================================================================
    // Array constructors and operations
    // ========================================================================
    {"array", FPTR(array)},
    {"array_int", FPTR(array_int)},
    {"array_int64", FPTR(array_int64)},
    {"array_float", FPTR(array_float)},
    {"array_get", FPTR(array_get)},
    // rank-one admitted primitive lanes, bounds and live view resolution only.
    {"lambda_array_primitive_index", FPTR(lambda_array_primitive_index),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"array_num_get", FPTR(array_num_get)},
    {"array_spreadable", FPTR(array_spreadable)},
    {"array_plain", FPTR(array_plain)},
    {"for_window", FPTR(for_window)},
    {"array_push", FPTR(array_push)},
    {"array_push_verbatim", FPTR(array_push_verbatim)},
    {"array_push_capture", FPTR(array_push_capture)},
    {"array_push_spread", FPTR(array_push_spread)},
    {"seq_spread_value", FPTR(seq_spread_value)},
    {"seq_spread_item", FPTR(seq_spread_item)},
    {"array_end", FPTR(array_end)},
    {"array_end_flat", FPTR(array_end_flat)},
    {"array_end_pointers", FPTR(array_end_pointers)},
    // These addresses must leave the symbol table with the disabled PDF backend.
#ifndef LAMBDA_NO_PDF
    {"pdf_parse_content_stream", FPTR(pdf_parse_content_stream)},
    {"fn_pdf_parse_content_stream", FPTR(fn_pdf_parse_content_stream)},
    {"fn_ps_scan", FPTR(fn_ps_scan)},
    {"fn_ps_read", FPTR(fn_ps_read)},
    {"fn_ps_png", FPTR(fn_ps_png)},
    {"fn_pdf_register_svg_image_resolver", FPTR(fn_pdf_register_svg_image_resolver)},
#endif
    // typed array constructors
    {"array_float_new", FPTR(array_float_new)},
    {"array_float_set", FPTR(array_float_set)},
    {"array_int_new", FPTR(array_int_new)},
    {"array_num_new", FPTR(array_num_new)},
    {"array_num_new_uninit", FPTR(array_num_new_uninit)},
    {"array_int_set", FPTR(array_int_set)},
    {"array_num_new", FPTR(array_num_new)},
    {"array_num_new_ndim", FPTR(array_num_new_ndim)},
    {"array_num_at_nd", FPTR(array_num_at_nd)},
    // the N-D subscript lowering reads a non-native key through this (LR07-34)
    {"fn_int64_index", FPTR(fn_int64_index)},
    {"fn_index_nd", FPTR(fn_index_nd)},
    {"array_num_set_nd", FPTR(array_num_set_nd)},
    {"array_num_set_item", FPTR(array_num_set_item)},
    {"fn_index_assign", FPTR(fn_index_assign)},

    // ========================================================================
    // List operations
    // ========================================================================
    {"list", FPTR(list)},
    {"list_push", FPTR(list_push)},
    {"list_push_spread", FPTR(list_push_spread)},
    {"list_get", FPTR(list_get)},
    {"list_end", FPTR(list_end)},
    {"list_end_item", FPTR(list_end_item)},
    {"list_collapse_value", FPTR(list_collapse_value)},
    {"list_collapse_item", FPTR(list_collapse_item)},
    {"slot_image", FPTR(slot_image)},

    // ========================================================================
    // Map, Element, Object operations
    // ========================================================================
    {"map", FPTR(map)},
    {"map_with_type_tl", FPTR(map_with_type_tl)},
    {"map_fill", FPTR(map_fill)},
    {"map_alloc_for_type", FPTR(map_alloc_for_type),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR)}},
    // These shared slot kernels only decode/store existing descriptor storage.
    {"set_field_value", FPTR(set_field_value),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(2, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES | JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"lambda_set_field_f64", FPTR(lambda_set_field_f64),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_NUMBER_STACK_PRESERVES | JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"map_shape_field_to_item", FPTR(map_shape_field_to_item),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_RAW_NON_GC_POINTER),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"map_get", FPTR(map_get)},
    {"map_literal_begin", FPTR(map_literal_begin)},
    {"map_literal_put", FPTR(map_literal_put)},
    {"map_literal_spread", FPTR(map_literal_spread)},
    {"map_literal_build", FPTR(map_literal_build)},
    {"elmt", FPTR(elmt)},
    {"elmt_with_tl", FPTR(elmt_with_tl)},
    {"elmt_content_begin", FPTR(elmt_content_begin)},
    {"output_content_append", FPTR(output_content_append)},
    {"output_content_checkpoint", FPTR(output_content_checkpoint)},
    {"output_content_rewind", FPTR(output_content_rewind)},
    {"output_content_is_virtual", FPTR(output_content_is_virtual)},
    {"fn_call_emit", FPTR(fn_call_emit)},
    {"elmt_literal_begin", FPTR(elmt_literal_begin)},
    {"elmt_dynamic_begin", FPTR(elmt_dynamic_begin)},
    {"elmt_fill", FPTR(elmt_fill)},
    {"elmt_get", FPTR(elmt_get)},
    {"object", FPTR(object)},
    {"object_with_data", FPTR(object_with_data)},
    {"object_with_tl", FPTR(object_with_tl)},
    {"object_from_fields", FPTR(object_from_fields)},
    {"lambda_object_type_value", FPTR(lambda_object_type_value)},
    {"lambda_object_capture_method", FPTR(lambda_object_capture_method)},
    {"lambda_object_copy_environment", FPTR(lambda_object_copy_environment)},
    {"lambda_object_prepare_method_call", FPTR(lambda_object_prepare_method_call)},
    {"object_content_fill", FPTR(object_content_fill)},
    {"object_get", FPTR(object_get)},
    {"object_type_set_method", FPTR(object_type_set_method)},
    {"object_type_set_constraint", FPTR(object_type_set_constraint)},

    // ========================================================================
    // Boxing / unboxing / type checks
    // ========================================================================
    // These representation readers inspect existing payloads only; none can
    // allocate Lambda GC memory or re-enter generated code.
    {"is_truthy", FPTR(is_truthy),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    // push_d only encodes an inline float or writes a number-stack home;
    // side-stack growth cannot collect GC objects (D6.2.2, D6.3.2).
    {"push_d", FPTR(push_d),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR)}},
    {"complex_new", FPTR(complex_new)},
    {"lambda_item_adopt_scalar_home", FPTR(lambda_item_adopt_scalar_home),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_RAW_NON_GC_POINTER),
      JIT_IMPORT_RESULT_SCALAR_STABLE |
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    // v3 pending resolution is the MIR pending-pair materialization intrinsic.
    // Its `AutoAssertNoGC` guard is part of the emitter contract: marking this
    // call MAY_GC would recursively try to materialize its pending argument.
    {"lambda_item_resolve_pending", FPTR(lambda_item_resolve_pending),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"box_int64_value", FPTR(box_int64_value),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR)}},
    // C16 canonical int encoder — the flex-int promote lane's cold path.
    {"int2it", FPTR(int2it),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES}},

    // String/binary builders and the arg-extreme pair, declared `&TYPE_ANY`.
    // Every return path was read:
    //   trim/trim_start/trim_end/lower/upper -> ItemError | ItemNull |
    //       str_item (the input string Item) | s2it | y2it  — string/symbol
    //       POINTERS, never a number home
    //   join2      -> ItemError | s2it
    //   find3      -> fn_find_impl: ItemError | {.array}
    //   replace3/4 -> fn_replace_impl: ItemError | ItemNull | str_item | s2it | y2it
    //   split2     -> ItemError | fn_array_split (ItemError | {.array}) | {.array}
    //   binary     -> the input when already BINARY | ItemError | x2it(bin) |
    //       binary_from_typed_array / _dataview (ItemError | ItemNull | x2it)
    //   argmin/max -> vector_arg_extreme: ItemError | ItemNull | i2it (INLINE
    //       int boxing — an index, not a number-stack home)
    //
    // Deliberately NOT claimed: `fn_string_ascii_at`, whose non-string path
    // falls back to `item_at()` and can hand back any element, wide included.
    {"fn_binary", FPTR(fn_binary),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_find3", FPTR(fn_find3),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    // fused length returns an inline count or the original Error Item.
    {"fn_len_find2", FPTR(fn_len_find2),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_len_find3", FPTR(fn_len_find3),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_replace3", FPTR(fn_replace),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_replace4", FPTR(fn_replace4),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_join2", FPTR(fn_join2),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    // split dispatches native arrays, text and RE2 patterns without guest callbacks.
    {"lambda_split_spans", FPTR(lambda_split_spans), JIT_IMPORT_STABLE_ITEM},
    {"lambda_span_field", FPTR(lambda_span_field), JIT_IMPORT_STABLE_ITEM},
    {"lambda_span_len", FPTR(lambda_span_len), JIT_IMPORT_STABLE_ITEM},
    {"lambda_span_compare", FPTR(lambda_span_compare), JIT_IMPORT_STABLE_ITEM},
    {"lambda_span_find", FPTR(lambda_span_find), JIT_IMPORT_STABLE_ITEM},
    {"lambda_span_slice", FPTR(lambda_span_slice), JIT_IMPORT_STABLE_ITEM},
    {"lambda_span_int", FPTR(lambda_span_int), JIT_IMPORT_STABLE_ITEM},
    {"fn_split2", FPTR(fn_split),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_trim", FPTR(fn_trim),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_trim_start", FPTR(fn_trim_start),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_trim_end", FPTR(fn_trim_end),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_lower", FPTR(fn_lower),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_upper", FPTR(fn_upper),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_argmin", FPTR(fn_argmin),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_argmax", FPTR(fn_argmax),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},

    // Container builders declared `&TYPE_ANY`: every return path is an Array
    // (or ArrayNum) or an error Item — verified by reading each body — so the
    // caller's classify-and-rehome cluster is waste. Same treatment as
    // `fn_fill` above, and the same reason the type-driven rule cannot reach
    // them: ANY *is* wide-capable, so it correctly declines to narrow.
    //
    // Effects are deliberately conservative — MAY_GC because they allocate,
    // REENTRY_UNKNOWN because `sort` can call a user comparator. Only the
    // RESULT_SCALAR_STABLE bit is being claimed here.
    {"fn_take", FPTR(fn_take),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_drop", FPTR(fn_drop),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_unique", FPTR(fn_unique),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_reverse", FPTR(fn_reverse),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_reshape", FPTR(fn_reshape),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_sort1", FPTR(fn_sort1),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_sort2", FPTR(fn_sort2),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"fn_slice3", FPTR(fn_slice3),
     // slicing copies/views runtime data and never invokes a guest callback.
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"pn_push", FPTR(pn_push),
     // a certified element contract can invoke its nominal constraint.
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"pn_splice", FPTR(pn_splice),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},

    // fn_fill's every return path is a container or an error Item — Array
    // (n == 0, and the spreadable non-numeric case) or ArrayNum (ELEM_INT /
    // UINT64 / FLOAT / BOOL), plus its two `ItemError`s and the argument error
    // that GUARD_ERROR2 propagates. None is a number-home-backed wide scalar,
    // so the caller's classify-and-rehome cluster is pure waste — 8 of the 17
    // adopt sites left across AWFY under v3, the largest single source.
    //
    // The type-driven rule (mir.c) cannot reach this: `fill` is declared
    // `&TYPE_ANY`, which IS wide-capable, so it correctly declines to narrow.
    // The proof is in the body, hence an explicit row. It allocates
    // (heap_calloc / array_int_new / array_num_new) so MAY_GC, and it calls no
    // user code so no re-entry. NUMBER_STACK_PRESERVES is deliberately NOT
    // claimed: it pushes nothing today, but that is a stronger promise than
    // this fix needs, and RESULT_SCALAR_STABLE alone already elides the adopt.
    {"fn_fill", FPTR(fn_fill),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_RESULT_SCALAR_STABLE}},

    // int2it_lane returns an inline Item; stable metadata keeps the live
    // result out of an activation scalar home.
    {"int2it_lane", FPTR(int2it_lane),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE |
      JIT_IMPORT_NUMBER_STACK_PRESERVES}},

    {"lambda_int_lane_to_double_c", FPTR(lambda_int_lane_to_double_c),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR)}},

    {"lambda_float_null_lane_c", FPTR(lambda_float_null_lane_c),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR}},

    {"lambda_double_to_int_lane_c", FPTR(lambda_double_to_int_lane_c),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR)}},

    {"lambda_item_to_int_lane_c", FPTR(lambda_item_to_int_lane_c),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR)}},

    {"lambda_int_lane_add_slow", FPTR(lambda_int_lane_add_slow),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR)}},

    {"lambda_int_lane_sub_slow", FPTR(lambda_int_lane_sub_slow),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR)}},

    {"lambda_int_lane_mul_slow", FPTR(lambda_int_lane_mul_slow),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR)}},
    {"lambda_int_lane_divmod_slow", FPTR(lambda_int_lane_divmod_slow),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR)}},
    {"int2it_i64", FPTR(int2it_i64),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES}},
    {"box_uint64_value", FPTR(box_uint64_value),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR)}},
    {"owned_item_slot_read", FPTR(owned_item_slot_read),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(3, JIT_VALUE_NON_GC_SCALAR)}},
    {"lambda_capture_home_new", FPTR(lambda_capture_home_new),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM)}},
    {"lambda_capture_home_read", FPTR(lambda_capture_home_read),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_GC_POINTER)}},
    {"lambda_capture_home_store", FPTR(lambda_capture_home_store),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM)}},
    {"owned_item_slot_store", FPTR(owned_item_slot_store),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(3, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"lambda_module_var_store", FPTR(lambda_module_var_store),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(2, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"lambda_module_var_at", FPTR(lambda_module_var_at),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    // Logical cached units scan an already-allocated Runtime index.
    {"lambda_module_state_for_unit", FPTR(lambda_module_state_for_unit),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_NON_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"lambda_name_id_to_item", FPTR(lambda_name_id_to_item),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"lambda_module_name_id_at", FPTR(lambda_module_name_id_at),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    // D7.4.3: a NameId lookup has no Item carrier and preserves the error lane.
    {"lambda_active_module_name_id", FPTR(lambda_active_module_name_id),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED |
      // D9.3.1 scopes nested module activation, while linked entries are
      // append-only. An existing index therefore identifies the same NameId
      // throughout a generated function's effect-bounded loop.
      JIT_IMPORT_LOOP_STABLE_SCALAR,
      // Name-id lookup only reads the active module table and cannot publish
      // an error carrier, so its raw scalar result preserves the lane.
      JIT_EXCEPTION_PRESERVES}},
    {"lambda_active_module_name_item", FPTR(lambda_active_module_name_item),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE |
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED |
      // The helper only selects a sealed NameId and resolves an existing
      // NamePool entry; it neither allocates nor publishes an error carrier.
      JIT_EXCEPTION_PRESERVES}},
    // push_k returns a GC-owned DateTime Item, so generic scalar-home adoption
    // would only add a dead number slot after the DateTime stack cutover.
    {"push_k", FPTR(push_k),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES}},
    {"item_keys", FPTR(item_keys)},
    {"symbol_key_list_free", FPTR(symbol_key_list_free)},
    {"item_attr", FPTR(item_attr)},
    {"item_type_id", FPTR(item_type_id),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"item_at", FPTR(item_at)},
    {"get_ascii_char_string", FPTR(get_ascii_char_string),
     // the initialized character table has static storage and never allocates.
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_NUMBER_STACK_PRESERVES | JIT_IMPORT_ARGS_BORROWED_AUDITED,
      JIT_EXCEPTION_PRESERVES}},
    {"fn_string_ascii_at", FPTR(fn_string_ascii_at),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"fn_string_ord_at", FPTR(fn_string_ord_at),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"fn_string_char_word", FPTR(fn_string_char_word),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED | JIT_IMPORT_LOOP_STABLE_SCALAR,
      JIT_EXCEPTION_PRESERVES}},
    {"it2l", FPTR(it2l),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"it2u", FPTR(it2u),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"it2d", FPTR(it2d),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"it2k", FPTR(it2k),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"it2i", FPTR(it2i),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"it2b", FPTR(it2b),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"it2s", FPTR(it2s),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    // Binary owns a distinct descriptor, so generated code must not resolve its unbox through it2s.
    {"it2x", FPTR(it2x),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"fn_to_cstr", FPTR(fn_to_cstr)},
    {"coerce_num_sized", FPTR(coerce_num_sized)},
    {"coerce_uint64", FPTR(coerce_uint64)},
    {"ensure_typed_array", FPTR(ensure_typed_array)},

    // ========================================================================
    // Arithmetic and comparison operators
    // ========================================================================
    {"fn_add", FPTR(fn_add)},
    {"fn_sub", FPTR(fn_sub)},
    {"fn_mul", FPTR(fn_mul)},
    {"lambda_decimal_binary", FPTR(lambda_decimal_binary), JIT_IMPORT_STABLE_ITEM},
    {"fn_div", FPTR(fn_div)},
    {"fn_idiv", FPTR(fn_idiv)},
    {"fn_mod", FPTR(fn_mod)},
    {"fn_pow", FPTR(fn_pow)},
    // value-level union lowers through the generic runtime helper in MIR.
    {"fn_union", FPTR(fn_union)},
    {"fn_intersect", FPTR(fn_intersect)},
    {"fn_exclude", FPTR(fn_exclude)},
    {"fn_pos", FPTR(fn_pos)},
    {"fn_neg", FPTR(fn_neg)},
    {"fn_eq", FPTR(fn_eq)},
    {"fn_eq_value", FPTR(fn_eq_value)},
    {"fn_ne_value", FPTR(fn_ne_value)},
    {"fn_not_value", FPTR(fn_not_value)},
    {"fn_ref_eq_value", FPTR(fn_ref_eq_value)},
    {"fn_ne", FPTR(fn_ne)},
    // PTH32/PTH40/PTH45v2: the reference forms. MIR Direct emits a boxed call
    // to each, the same helper the T0 interpreter calls (rule 13).
    {"fn_force", FPTR(fn_force)},
    {"fn_address_of", FPTR(fn_address_of)},
    {"fn_ref_eq", FPTR(fn_ref_eq)},
    // Tier 3 (PTH60v3): the CRUD statements and the transaction boundary.
    {"fn_put_member", FPTR(fn_put_member)},
    {"fn_put_node", FPTR(fn_put_node)},
    {"fn_put_before", FPTR(fn_put_before)},
    {"fn_put_after", FPTR(fn_put_after)},
    {"fn_put_into", FPTR(fn_put_into)},
    {"fn_del_member", FPTR(fn_del_member)},
    {"fn_del_node", FPTR(fn_del_node)},
    {"fn_commit", FPTR(fn_commit)},
    {"fn_rollback", FPTR(fn_rollback)},
    {"fn_open_begin", FPTR(fn_open_begin)},
    {"fn_open_end", FPTR(fn_open_end)},
    // String pointer equality only reads immutable bytes and calls memcmp;
    // a generated success arm need not publish roots for it (D6.3.2).
    {"fn_str_eq_ptr", FPTR(fn_str_eq_ptr),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_RAW_GC_POINTER)}},
    {"fn_sym_eq_ptr", FPTR(fn_sym_eq_ptr)},
    {"fn_lt", FPTR(fn_lt)},
    {"fn_gt", FPTR(fn_gt)},
    {"fn_le", FPTR(fn_le)},
    {"fn_ge", FPTR(fn_ge)},
    {"vec_cmp", FPTR(vec_cmp)},
    {"fn_and", FPTR(fn_and)},
    {"fn_or", FPTR(fn_or)},
    // numeric dispatch/boxing can allocate but never calls guest code;
    // leave collection conservative while allowing bounded leaf expansion.
#define JIT_NUMERIC_NO_REENTRY(name, result) \
    {#name, FPTR(name), {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, result, 0}}
    JIT_NUMERIC_NO_REENTRY(fn_band_item, JIT_VALUE_BOXED_ITEM),
    JIT_NUMERIC_NO_REENTRY(fn_bor_item, JIT_VALUE_BOXED_ITEM),
    JIT_NUMERIC_NO_REENTRY(fn_bxor_item, JIT_VALUE_BOXED_ITEM),
    JIT_NUMERIC_NO_REENTRY(fn_bnot_item, JIT_VALUE_BOXED_ITEM),
    JIT_NUMERIC_NO_REENTRY(fn_shl_item, JIT_VALUE_BOXED_ITEM),
    JIT_NUMERIC_NO_REENTRY(fn_shr_item, JIT_VALUE_BOXED_ITEM),
    JIT_NUMERIC_NO_REENTRY(fn_ushr_item, JIT_VALUE_BOXED_ITEM),
    JIT_NUMERIC_NO_REENTRY(fn_int, JIT_VALUE_UNKNOWN),
    JIT_NUMERIC_NO_REENTRY(fn_float, JIT_VALUE_UNKNOWN),
    // Unicode conversion reads scalar/text payloads and never calls guest code.
    JIT_NUMERIC_NO_REENTRY(fn_chr, JIT_VALUE_UNKNOWN),
    JIT_NUMERIC_NO_REENTRY(fn_ord, JIT_VALUE_UNKNOWN),
#undef JIT_NUMERIC_NO_REENTRY
    {"fn_is", FPTR(fn_is)},
    {"fn_subtype", FPTR(fn_subtype)},
    {"fn_is_nan", FPTR(fn_is_nan)},
    {"fn_in", FPTR(fn_in)},
    {"fn_at", FPTR(fn_at)},
    {"fn_of", FPTR(fn_of)},

    // ========================================================================
    // Pipe operations
    // ========================================================================
    {"fn_pipe_map", FPTR(fn_pipe_map)},
    {"pipe_end", FPTR(pipe_end)},
    {"fn_pipe_where", FPTR(fn_pipe_where)},
    {"fn_pipe_call", FPTR(fn_pipe_call)},
#if !defined(LAMBDA_NO_FILE_IO) && !defined(LAMBDA_NO_TASKS)
    {"fn_shell_is_stream", FPTR(fn_shell_is_stream)},
    {"fn_shell_record_stage", FPTR(fn_shell_record_stage)},
#endif
    {"fn_seq_count", FPTR(fn_seq_count)},
    {"iter_len", FPTR(iter_len)},
    {"fn_len_checked", FPTR(fn_len_checked), JIT_IMPORT_STABLE_ITEM},
    {"fn_count_checked", FPTR(fn_count_checked), JIT_IMPORT_STABLE_ITEM},
    {"fn_len", FPTR(fn_len)},
    {"iter_key_at", FPTR(iter_key_at)},
    {"iter_val_at", FPTR(iter_val_at)},

    // ========================================================================
    // Unboxed system functions (native types, no Item boxing overhead)
    // ========================================================================
    {"fn_pow_u", FPTR(fn_pow_u)},
    {"fn_min2_u", FPTR(fn_min2_u), JIT_IMPORT_PURE_SCALAR},
    {"fn_max2_u", FPTR(fn_max2_u), JIT_IMPORT_PURE_SCALAR},
    {"fn_abs_f", FPTR(fn_abs_f), JIT_IMPORT_PURE_SCALAR},
    {"fabs", FPTR(fabs), JIT_IMPORT_PURE_SCALAR},
    JIT_LIBM_LEAVES(JIT_LIBM_IMPORT_ROW)
#ifndef LAMBDA_NO_JS
    {"js_math_pow_d", FPTR(js_math_pow_d), JIT_IMPORT_PURE_SCALAR},
#endif // LAMBDA_NO_JS
    // collection length — type-specialized native variants
    {"fn_len_l", FPTR(fn_len_l), JIT_IMPORT_READ_ONLY_LENGTH},
    {"fn_len_s", FPTR(fn_len_s), JIT_IMPORT_READ_ONLY_LENGTH},

    // ========================================================================
    // String operations (non-sys-func entries)
    // ========================================================================
    {"fn_strcat", FPTR(fn_strcat)},
    {"fn_strcat_chr", FPTR(fn_strcat_chr)},
    {"fn_strcat3", FPTR(fn_strcat3)},
    {"fn_strcat4", FPTR(fn_strcat4)},
    {"fn_strcat5", FPTR(fn_strcat5)},
    {"fn_strcat6", FPTR(fn_strcat6)},
    {"fn_strcat_many", FPTR(fn_strcat_many)},
    {"fn_strcat_values", FPTR(fn_strcat_values)},
    {"fn_string_freeze", FPTR(fn_string_freeze),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_GC_POINTER), JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"fn_normalize", FPTR(fn_normalize)},
    {"fn_substring", FPTR(fn_substring)},
    {"fn_join", FPTR(fn_join)},
    {"fn_join_consume_open_array", FPTR(fn_join_consume_open_array)},
    {"fn_join_fresh_array_item", FPTR(fn_join_fresh_array_item)},
    // native String* variants for string functions
    {"fn_ord_str", FPTR(fn_ord_str)},

    // ========================================================================
    // ========================================================================
    // Function creation and calls
    // ========================================================================
    {"to_fn_n", FPTR(to_fn_n)},
    {"to_fn_named", FPTR(to_fn_named)},
    {"to_closure", FPTR(to_closure)},
    {"to_closure_named", FPTR(to_closure_named)},
    {"fn_call", FPTR(fn_call)},
    {"fn_call1", FPTR(fn_call1)},
    {"fn_call2", FPTR(fn_call2)},
    {"fn_call3", FPTR(fn_call3)},

    // ========================================================================
    // Heap allocation
    // ========================================================================
    {"heap_calloc", FPTR(heap_calloc)},
    {"heap_calloc_closure_env", FPTR(heap_calloc_closure_env),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR)}},
    {"heap_calloc_class", FPTR(heap_calloc_class)},
    {"heap_gc_root_slot_new", FPTR(heap_gc_root_slot_new)},
    {"heap_data_calloc", FPTR(heap_data_calloc)},
    {"heap_create_name", FPTR(heap_create_name)},
    {"heap_create_symbol", FPTR(heap_create_symbol)},
    {"heap_strcpy", FPTR(heap_strcpy)},

    // ========================================================================
    // Type system and pattern matching
    // ========================================================================
    // this is a bounded read of the context's static literal-type table.
    {"base_type", FPTR(base_type),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_NON_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR)}},
    {"const_type", FPTR(const_type)},
    {"const_pattern", FPTR(const_pattern)},
    {"const_pattern_with_tl", FPTR(const_pattern_with_tl)},
    {"target_equal", FPTR(target_equal)},
    {"fn_query", FPTR(fn_query)},
    {"fn_step_items", FPTR(fn_step_items)},
    {"fn_step_closure", FPTR(fn_step_closure)},
    {"fn_navigate_value", FPTR(fn_navigate_value)},
    {"fn_to", FPTR(fn_to)},
    {"fn_range_bound_error", FPTR(fn_range_bound_error)},

    // ========================================================================
    // Field access / indexing
    // ========================================================================
    {"fn_index", FPTR(fn_index)},
    {"fn_index_set", FPTR(fn_index_set)},
    // Member reads never leave a wide payload above the caller's watermark:
    // int64/uint64 map fields come back as `l2it(field_ptr)` pointing at the
    // map's own persistent storage (D6.2.2), native lanes box inline, and the
    // two metadata arms that used to call box_int64_value (path.size,
    // datetime.unix) now box inline as v5 `int`. Audited to skip the adopt
    // sequence entirely — this row alone is ~80% of the post-P2.6 helper
    // adopts (havlak 78, deltablue 148, richards 49, json 43).
    {"fn_member", FPTR(fn_member),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES}},
    {"fn_member_by_id", FPTR(fn_member_by_id),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES}},
    // ========================================================================
    // Path functions
    // ========================================================================
    {"path_new", FPTR(path_new)},
    {"lambda_context_path", FPTR(lambda_context_path)},
    {"path_new_authority", FPTR(path_new_authority)},
    {"path_extend", FPTR(path_extend)},
    {"path_extend_len", FPTR(path_extend_len)},
    {"path_extend_int", FPTR(path_extend_int)},
    {"path_select_parent", FPTR(path_select_parent)},
    {"path_select_root", FPTR(path_select_root)},
    {"path_concat", FPTR(path_concat)},
    {"path_wildcard", FPTR(path_wildcard)},
    {"path_wildcard_recursive", FPTR(path_wildcard_recursive)},
    {"path_resolve_for_iteration", FPTR(path_resolve_for_iteration)},
    // computed `[k]` steps of a path literal and the static steps after them
    {"fn_path_key", FPTR(fn_path_key)},
    {"fn_path_step", FPTR(fn_path_step)},

    // ========================================================================
    // Variadic support
    // ========================================================================
    {"set_vargs", FPTR(set_vargs)},
    {"restore_vargs", FPTR(restore_vargs)},

    // ========================================================================
    // Procedural extras
    // ========================================================================
    {"pn_output_append", FPTR(pn_output_append)},

    // ========================================================================
    // Sort helper
    // ========================================================================
    {"fn_order_rows", FPTR(fn_order_rows)},
    {"fn_group_by_keys", FPTR(fn_group_by_keys)},
    {"fn_join_seed_tuples", FPTR(fn_join_seed_tuples)},
    {"fn_hash_join_tuples", FPTR(fn_hash_join_tuples)},
    {"fn_cross_join_tuples", FPTR(fn_cross_join_tuples)},

    // ========================================================================
    // Array/map mutation (procedural)
    // ========================================================================
    {"fn_array_set", FPTR(fn_array_set)},
    {"lambda_array_set_checked_item", FPTR(lambda_array_set_checked_item)},
    {"lambda_array_set_checked_preplanned", FPTR(lambda_array_set_checked_preplanned)},
    {"lambda_array_path_set_checked", FPTR(lambda_array_path_set_checked)},
    {"lambda_array_path_set_checked_inplace", FPTR(lambda_array_path_set_checked_inplace)},
    {"lambda_array_mask_assign_checked", FPTR(lambda_array_mask_assign_checked)},
    {"lambda_array_mask_assign_checked_inplace", FPTR(lambda_array_mask_assign_checked_inplace)},
    {"lambda_array_set_nd_checked", FPTR(lambda_array_set_nd_checked)},
    {"lambda_array_set_nd_checked_inplace", FPTR(lambda_array_set_nd_checked_inplace)},
    {"fn_mutable_value", FPTR(fn_mutable_value)},
    {"fn_map_set", FPTR(fn_map_set)},
    // Tune29 §19.1 effect audit: both set one COW bit on a container header
    // and return their argument; they neither allocate nor re-enter.
    {"cow_mark_shared", FPTR(cow_mark_shared),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES | JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"array_num_set_cow_idx", FPTR(array_num_set_cow_idx)},
    {"index_assign_cow", FPTR(index_assign_cow)},
    {"cow_capture_value", FPTR(cow_capture_value),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES | JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"cow_capture_value_profiled", FPTR(cow_capture_value_profiled),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES | JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"lambda_exec_profile_note_call", FPTR(lambda_exec_profile_note_call),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_NUMBER_STACK_PRESERVES | JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    // Binding now uses the same non-allocating share mark as insertion;
    // the profiled arm only updates bounded diagnostic counters (D6.3.2).
    {"cow_bind_var", FPTR(cow_bind_var),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES | JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"cow_bind_rmw_handle", FPTR(cow_bind_rmw_handle)},
    {"cow_bind_rmw_root", FPTR(cow_bind_rmw_root),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) | JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES | JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"cow_prepare_write", FPTR(cow_prepare_write)},
    {"cow_prepare_write_profiled", FPTR(cow_prepare_write_profiled)},
    {"lambda_array_scalar_snapshot", FPTR(lambda_array_scalar_snapshot),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_NUMBER_STACK_PRESERVES | JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"member_set_cow", FPTR(member_set_cow)},
    {"member_set_cow_profiled", FPTR(member_set_cow_profiled)},
    {"map_set_cow", FPTR(map_set_cow)},
    {"map_set_cow_resolved", FPTR(map_set_cow_resolved),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(2, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(3, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(4, JIT_VALUE_RAW_NON_GC_POINTER)}},
    {"map_set_cow_resolved_profiled", FPTR(map_set_cow_resolved_profiled),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(2, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(3, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(4, JIT_VALUE_RAW_NON_GC_POINTER)}},
    {"cow_path_set_raw", FPTR(cow_path_set_raw)},
    {"cow_path_set", FPTR(cow_path_set)},
    {"cow_path_borrow", FPTR(cow_path_borrow)},
    {"cow_path_borrow_fixed", FPTR(cow_path_borrow_fixed)},
    {"cow_path_borrow_typed_map_field", FPTR(cow_path_borrow_typed_map_field)},
    {"cow_place_leaf", FPTR(cow_place_leaf)},
    {"cow_place_leaf_keys", FPTR(cow_place_leaf_keys)},
    {"cow_path_borrow_keys", FPTR(cow_path_borrow_keys)},
    {"lambda_var_home_check_kind", FPTR(lambda_var_home_check_kind)},
    {"cow_path_index", FPTR(cow_path_index)},
    {"cow_path_set_keys", FPTR(cow_path_set_keys)},
    {"cow_path_set_inplace", FPTR(cow_path_set_inplace)},
    // open growth clears its certificate before pushing, so it cannot invoke
    // a certified element constraint; allocation remains conservative.
    {"pn_push_cow", FPTR(pn_push_cow),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"pn_splice_cow", FPTR(pn_splice_cow)},

    // ========================================================================
    // Bitwise helper
    // ========================================================================

    // ========================================================================
    // VMap functions
    // ========================================================================
    {"vmap_new", FPTR(vmap_new)},
    {"vmap_from_array", FPTR(vmap_from_array)},
    {"vmap_set", FPTR(vmap_set)},
    {"vmap_set_cow", FPTR(vmap_set_cow)},

    // ========================================================================
    // Container boxing / error conversion
    // ========================================================================
    {"p2it", FPTR(p2it)},
    {"err2it", FPTR(err2it)},
    {"it2err", FPTR(it2err)},
    {"lambda_type_check", FPTR(lambda_type_check)},
    {"lambda_type_check_lazy", FPTR(lambda_type_check_lazy)},
    {"lambda_report_boundary_failure", FPTR(lambda_report_boundary_failure)},
    {"lambda_error_stamp_site", FPTR(lambda_error_stamp_site)},
    {"lambda_raise_operand", FPTR(lambda_raise_operand)},
    {"lambda_fn_colour_arg_check", FPTR(lambda_fn_colour_arg_check)},
    {"fn_apply1_effects", FPTR(fn_apply1_effects)},
    {"fn_apply2_effects", FPTR(fn_apply2_effects)},
    {"fn_input_template_url", PROFILE_FILE_IO_FPTR(fn_input_template_url)},
    {"lambda_fn_colour_guard_list", FPTR(lambda_fn_colour_guard_list)},
    {"lambda_apply_args_guarded", FPTR(lambda_apply_args_guarded)},
    {"lambda_type_check_env", FPTR(lambda_type_check_env)},
    {"lambda_type_check_env_status", FPTR(lambda_type_check_env_status)},
    {"lambda_type_check_captured_env_status", FPTR(lambda_type_check_captured_env_status)},
    {"lambda_value_type_is_exact", FPTR(lambda_value_type_is_exact)},
    {"lambda_type_value_from_contract", FPTR(lambda_type_value_from_contract)},
    // admission returns only a container or defect; contract/site pointers are
    // immutable metadata, while the fallback remains allocating and conservative
    {"lambda_fill_for_contract", FPTR(lambda_fill_for_contract),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(2, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(3, JIT_VALUE_RAW_NON_GC_POINTER),
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    // certificate misses allocate pool metadata and can grow the intern table.
    {"lambda_array_rep_cert_resolve", FPTR(lambda_array_rep_cert_resolve),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_RAW_NON_GC_POINTER,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER)}},
    {"lambda_fill_for_contract_int_lane_resolved", FPTR(lambda_fill_for_contract_int_lane_resolved),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(2, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(3, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(4, JIT_VALUE_RAW_NON_GC_POINTER),
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"lambda_fill_primitive_bits", FPTR(lambda_fill_primitive_bits),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(3, JIT_VALUE_RAW_NON_GC_POINTER),
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"lambda_array_admit_numeric_contract", FPTR(lambda_array_admit_numeric_contract)},
    {"lambda_map_set_checked", FPTR(lambda_map_set_checked)},
    {"lambda_map_set_checked_inplace", FPTR(lambda_map_set_checked_inplace)},
    {"lambda_map_path_set_checked", FPTR(lambda_map_path_set_checked)},
    {"lambda_map_path_set_checked_inplace", FPTR(lambda_map_path_set_checked_inplace)},
    {"lambda_map_path_set_checked_keys", FPTR(lambda_map_path_set_checked_keys)},
    {"lambda_array_push_checked", FPTR(lambda_array_push_checked)},
    {"lambda_array_set_checked_inplace", FPTR(lambda_array_set_checked_inplace)},

    // ========================================================================
    // Runtime pool access
    // ========================================================================
    // ========================================================================
    // StringBuf functions (template literals)
    // ========================================================================
    {"stringbuf_new", FPTR(stringbuf_new)},
    {"stringbuf_append_str", FPTR(stringbuf_append_str)},
    {"stringbuf_append_str_n", FPTR(stringbuf_append_str_n)},
    {"stringbuf_to_string", FPTR(stringbuf_to_string)},

    // ========================================================================
    // JavaScript runtime functions
    // ========================================================================
#ifndef LAMBDA_NO_JS
    {"js_to_number", FPTR(js_to_number)},
    {"js_to_numeric", FPTR(js_to_numeric)},
    {"js_to_string", FPTR(js_to_string),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"js_make_string_len", FPTR(js_make_string_len),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE |
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED}},
    {"js_to_boolean", FPTR(js_to_boolean)},
    {"js_to_object", FPTR(js_to_object)},
    // Truthiness reads only the Item payload (including mpdecimal's zero bit);
    // it neither allocates nor invokes user code.
    {"js_is_truthy", FPTR(js_is_truthy),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM), 0, JIT_EXCEPTION_PRESERVES}},
    {"js_is_nullish", FPTR(js_is_nullish),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM), 0, JIT_EXCEPTION_PRESERVES}},
    {"js_is_object_value", FPTR(js_is_object_value),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM), 0, JIT_EXCEPTION_PRESERVES}},
    {"js_increment_numeric", FPTR(js_increment_numeric)},
    {"js_decrement_numeric", FPTR(js_decrement_numeric)},
    {"js_number_function", FPTR(js_number_function)},
    // addition retains its existing per-call reclaim; the other arithmetic
    // helpers retain their existing caller-extent lifetime with an explicit audit.
    {"js_add", FPTR(js_add), JIT_IMPORT_JS_NUMBER_BINARY(0)},
    {"js_subtract", FPTR(js_subtract), JIT_IMPORT_JS_NUMBER_BINARY(JIT_IMPORT_RESULT_CALLER_OWNED)},
    {"js_multiply", FPTR(js_multiply), JIT_IMPORT_JS_NUMBER_BINARY(JIT_IMPORT_RESULT_CALLER_OWNED)},
    {"js_divide", FPTR(js_divide), JIT_IMPORT_JS_NUMBER_BINARY(JIT_IMPORT_RESULT_CALLER_OWNED)},
    {"js_modulo", FPTR(js_modulo), JIT_IMPORT_JS_NUMBER_BINARY(JIT_IMPORT_RESULT_CALLER_OWNED)},
    {"js_power", FPTR(js_power), JIT_IMPORT_JS_NUMBER_BINARY(JIT_IMPORT_RESULT_CALLER_OWNED)},
    {"js_equal", FPTR(js_equal), JIT_IMPORT_STABLE_ITEM},
    {"js_strict_equal", FPTR(js_strict_equal), JIT_IMPORT_STABLE_ITEM},
    // Tune8 §2.1: js_less_than/_equal/js_greater_than/_equal collapsed into
    // js_compare(op, l, r). js_less_than and js_greater_than survive as
    // C-side thin wrappers for callers in js_runtime.cpp.
    {"js_compare", FPTR(js_compare), JIT_IMPORT_STABLE_ITEM},
    {"js_logical_not", FPTR(js_logical_not), JIT_IMPORT_STABLE_ITEM},
    {"js_bitwise_and", FPTR(js_bitwise_and), JIT_IMPORT_STABLE_ITEM},
    {"js_bitwise_or", FPTR(js_bitwise_or), JIT_IMPORT_STABLE_ITEM},
    {"js_bitwise_xor", FPTR(js_bitwise_xor), JIT_IMPORT_STABLE_ITEM},
    {"js_bitwise_not", FPTR(js_bitwise_not), JIT_IMPORT_STABLE_ITEM},
    {"js_double_to_int32", FPTR(js_double_to_int32), JIT_IMPORT_PURE_SCALAR},
    {"js_left_shift", FPTR(js_left_shift), JIT_IMPORT_STABLE_ITEM},
    {"js_right_shift", FPTR(js_right_shift), JIT_IMPORT_STABLE_ITEM},
    {"js_unsigned_right_shift", FPTR(js_unsigned_right_shift), JIT_IMPORT_STABLE_ITEM},

    {"js_unary_minus", FPTR(js_unary_minus)},
    {"js_bigint_constructor", FPTR(js_bigint_constructor)},
    {"js_bigint_as_int_n", FPTR(js_bigint_as_int_n)},
    {"js_bigint_as_uint_n", FPTR(js_bigint_as_uint_n)},
#endif // LAMBDA_NO_JS
    // BigInt constructors return immutable decimal objects on the GC heap;
    // they are not transient scalar homes and must not reserve one in JS MIR.
    {"bigint_from_int64", FPTR(bigint_from_int64),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES}},
    {"bigint_from_string", FPTR(bigint_from_string),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES}},
#ifndef LAMBDA_NO_JS
    {"js_typeof", FPTR(js_typeof), JIT_IMPORT_STABLE_ITEM},
    {"js_new_object", FPTR(js_new_object)},
    {"js_new_object_with_typemap", FPTR(js_new_object_with_typemap),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES}},
    {"js_new_literal_object_with_typemap", FPTR(js_new_literal_object_with_typemap),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES}},
#ifdef LAMBDA_JS_EXEC_PROFILE
    {"js_opt_trace_record", FPTR(js_opt_trace_record),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_NUMBER_STACK_PRESERVES, JIT_EXCEPTION_PRESERVES, 0}},
#endif
    {"js_get_key_default", FPTR(js_get_key_default)},

    {"js_property_lane_for_canonical_key", FPTR(js_property_lane_for_canonical_key),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_NON_GC_SCALAR, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES,
      JIT_EXCEPTION_PRESERVES, 0}},
    {"js_set", FPTR(js_set)},
    {"js_delete", FPTR(js_delete)},
    {"js_has_property", FPTR(js_has_property)},
    {"js_assignment_set_result", FPTR(js_assignment_set_result)},



    {"js_set_key_default", FPTR(js_set_key_default)},
    // Tune8 §2.2: strict-mode setter routes through js_set_key_policy
    // dispatcher; the 3-arg js_set_key_strict_policy is still used by C-side
    // callers (in js_globals.cpp and js_runtime.cpp) but no longer JIT-imported.
    {"js_set_key_policy", FPTR(js_set_key_policy)},
    {"js_private_property_set", FPTR(js_private_property_set)},
    {"js_create_data_property", FPTR(js_create_data_property)},
    // Recipes contain only realm-owned bytes and immediate Items.  The helper
    // allocates fresh observable strings and an ordinary object for each call.
    {"js_get_reference", FPTR(js_get_reference)},
    {"js_get_name_id", FPTR(js_get_name_id),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM}},






    {"js_array_new", FPTR(js_array_new)},
    // Compiler-owned values are inline Numbers; construction allocates the
    // fresh array but neither re-enters JS nor borrows a GC-visible payload.
    {"js_array_new_from_item", FPTR(js_array_new_from_item)},


    {"js_execution_interrupt_status", FPTR(js_execution_interrupt_status),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE, JIT_EXCEPTION_MAY_SET, 0}},
    // This constructs an Error Item; classing it as a scalar loses the carrier
    // when the SET lane routes a strict const-assignment exception.
    {"js_throw_const_assign", FPTR(js_throw_const_assign),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE, JIT_EXCEPTION_SETS, 0}},
    // Test262-only helpers share one catalog with the configured build gate.
#if JS_TEST262_FAST_PATHS
#define JS_TEST262_REGISTRY_ENTRY(name) {#name, FPTR(name)},
    JS_TEST262_FAST_PATH_CATALOG(JS_TEST262_REGISTRY_ENTRY)
#undef JS_TEST262_REGISTRY_ENTRY
#endif
    // always available: emitted unconditionally by JS class transpiler
    {"js_elements_get", FPTR(js_elements_get)},
    {"js_elements_set", FPTR(js_elements_set)},

    {"js_array_length", FPTR(js_array_length), JIT_IMPORT_RAW_SCALAR_PRESERVES},
    {"js_array_push", FPTR(js_array_push)},
    // JC15: rest-formal packing for generated span entries.
    {"js_args_rest_array", FPTR(js_args_rest_array)},
    {"js_alloc_env", FPTR(js_alloc_env)},
    {"js_env_rehome_scalars", FPTR(js_env_rehome_scalars), JIT_IMPORT_VOID_PRESERVES},
    // every result is an Error carrier, including allocation failure.
    {"js_throw_range_error", FPTR(js_throw_range_error),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_RAW_NON_GC_POINTER),
      JIT_IMPORT_RESULT_SCALAR_STABLE, JIT_EXCEPTION_SETS}},
    {"js_call_function", FPTR(js_call_function),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(2, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(3, JIT_VALUE_NON_GC_SCALAR)}},
    {"js_call_function_into", FPTR(js_call_function_into),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(2, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(3, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(4, JIT_VALUE_RAW_NON_GC_POINTER),
      JIT_IMPORT_RESULT_SCALAR_STABLE |
      JIT_IMPORT_ARGS_BORROWED_AUDITED,
      JIT_EXCEPTION_MAY_SET, 0}},
    {"js_apply_function", FPTR(js_apply_function)},


    {"js_construct_array_like", FPTR(js_construct_array_like),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(2, JIT_VALUE_BOXED_ITEM)}},
    // Ruby block lowering imports the JS/Lambda function pointer bridge directly.
    {"js_function_get_ptr", FPTR(js_function_get_ptr)},
    {"js_new_function_from_string", FPTR(js_new_function_from_string)},
    {"js_create_regex", FPTR(js_create_regex)},


    {"js_regexp_construct", FPTR(js_regexp_construct)},
    {"js_url_construct", FPTR(js_url_construct)},
    {"js_url_construct_with_base", FPTR(js_url_construct_with_base)},
    {"js_readable_stream_new", FPTR(js_readable_stream_new)},
    {"js_writable_stream_new", FPTR(js_writable_stream_new)},
    {"js_construct_value", FPTR(js_construct_value),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(2, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(3, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(4, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(5, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE |
      JIT_IMPORT_ARGS_BORROWED_AUDITED,
      JIT_EXCEPTION_MAY_SET, 0}},
    {"js_string_get_int", FPTR(js_string_get_int),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"js_elements_get_int", FPTR(js_elements_get_int),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE}},
    // The leaf only reads catalog/ASCII/string bytes and returns ItemNull on
    // every coercing, Unicode, or non-intrinsic case; the caller owns fallback.
    {"js_elements_set_int", FPTR(js_elements_set_int)},
    {"js_elements_set_int_completion", FPTR(js_elements_set_int_completion)},
    {"js_get_this", FPTR(js_get_this)},
    {"js_get_lexical_this_binding", FPTR(js_get_lexical_this_binding)},

    // DOM4 MIR lowering emits these names directly; omitting them leaves valid
    // runtime symbols invisible to import_resolver and aborts every document
    // compilation before layout can produce a tree.
    {"js_get_new_target", FPTR(js_get_new_target),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES,
      JIT_EXCEPTION_PRESERVES, 0}},



    {"js_console_log", FPTR(js_console_log)},
    // exception handling
    {"js_throw_value", FPTR(js_throw_value),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM, 0,
      JIT_IMPORT_RESULT_SCALAR_STABLE, JIT_EXCEPTION_SETS, 0}},
    {"js_error_lane_payload", FPTR(js_error_lane_payload),
     // Generic error carriers may materialize a JS Error through a constructor.
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES,
      JIT_EXCEPTION_PRESERVES, 0}},
    {"js_require_object_coercible", FPTR(js_require_object_coercible)},
    // Tune8 §2.3: js_throw_syntax_error / _reference_error replaced by
    // js_throw_named_error(kind, msg). C wrappers in js_runtime.cpp preserve
    // direct-call semantics for js_globals.cpp.
    {"js_throw_named_error", FPTR(js_throw_named_error),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_RESULT_SCALAR_STABLE, JIT_EXCEPTION_SETS, 0}},
    {"js_new_error_with_name", FPTR(js_new_error_with_name)},
    {"js_new_error_with_stack", FPTR(js_new_error_with_stack)},
    {"js_new_error_with_name_stack", FPTR(js_new_error_with_name_stack)},
    {"js_new_aggregate_error", FPTR(js_new_aggregate_error)},
    {"js_error_set_cause", FPTR(js_error_set_cause)},
    {"js_get_math_object_value", FPTR(js_get_math_object_value)},
    {"js_get_json_object_value", FPTR(js_get_json_object_value)},
    {"js_get_console_object_value", FPTR(js_get_console_object_value)},
    {"js_get_reflect_object_value", FPTR(js_get_reflect_object_value)},
    {"js_get_atomics_object_value", FPTR(js_get_atomics_object_value)},
    {"js_get_262_object_value", FPTR(js_get_262_object_value)},
    {"js_get_css_object_value", FPTR(js_get_css_object_value)},
    {"js_get_document_object_value", FPTR(js_get_document_object_value)},
    // process I/O
    {"js_process_stdout_write", FPTR(js_process_stdout_write)},
    {"js_get_process_argv", FPTR(js_get_process_argv)},
    {"js_get_process_object_value", FPTR(js_get_process_object_value)},
    // global functions
    {"js_parseInt", FPTR(js_parseInt)},
    {"js_parseFloat", FPTR(js_parseFloat)},
    {"js_isNaN", FPTR(js_isNaN)},
    {"js_isFinite", FPTR(js_isFinite)},
    {"js_string_fromCharCode", FPTR(js_string_fromCharCode)},
    {"js_string_fromCharCode_array", FPTR(js_string_fromCharCode_array)},
    {"js_string_fromCodePoint", FPTR(js_string_fromCodePoint)},
    {"js_string_fromCodePoint_array", FPTR(js_string_fromCodePoint_array)},
    {"js_console_log_multi", FPTR(js_console_log_multi), JIT_IMPORT_VOID_PRESERVES},
    // additional operators
    {"js_instanceof", FPTR(js_instanceof)},
    {"js_in", FPTR(js_in)},
    // object utilities
    {"js_object_keys", FPTR(js_object_keys)},
    {"js_for_in_keys", FPTR(js_for_in_keys)},
    {"js_for_in_key_is_live", FPTR(js_for_in_key_is_live), JIT_IMPORT_RAW_SCALAR_PRESERVES},
    {"js_object_get_own_property_names", FPTR(js_object_get_own_property_names)},
    {"js_object_get_own_property_symbols", FPTR(js_object_get_own_property_symbols)},
    {"js_object_create", FPTR(js_object_create)},
    {"js_object_define_property", FPTR(js_object_define_property)},
    {"js_object_define_properties", FPTR(js_object_define_properties)},
    {"js_object_get_own_property_descriptor", FPTR(js_object_get_own_property_descriptor)},
    {"js_object_get_own_property_descriptors", FPTR(js_object_get_own_property_descriptors)},
    {"js_set_function_name", FPTR(js_set_function_name), JIT_IMPORT_VOID_PRESERVES},
    {"js_set_function_name_if_anonymous", FPTR(js_set_function_name_if_anonymous), JIT_IMPORT_VOID_PRESERVES},

    {"js_set_class_name", FPTR(js_set_class_name), JIT_IMPORT_VOID_PRESERVES},





    {"js_mark_non_configurable", FPTR(js_mark_non_configurable), JIT_IMPORT_VOID_PRESERVES},
    {"js_to_property_key", FPTR(js_to_property_key)},
    {"js_set_function_source", FPTR(js_set_function_source),
     // Lazily materializes callable-code metadata and pool-root entries.
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES,
      JIT_EXCEPTION_PRESERVES,
      JIT_ARG_EFFECT(0, JIT_ARG_MAY_WRITE_THROUGH) |
      JIT_ARG_EFFECT(1, JIT_ARG_PERSISTENT_STORE)}},
    {"js_set_function_home_class", FPTR(js_set_function_home_class), JIT_IMPORT_VOID_PRESERVES},
    // JC13: the sole JIT dynamic-call entry; argument 5 is the rooted-span
    // ownership operand, so the rooted and copying calls share one row.
    {"js_call", FPTR(js_call),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM) |
      JIT_ARG_CLASS(2, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(3, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(4, JIT_VALUE_RAW_NON_GC_POINTER) |
      JIT_ARG_CLASS(5, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE |
      JIT_IMPORT_ARGS_BORROWED_AUDITED,
      JIT_EXCEPTION_MAY_SET, 0}},
    {"js_mark_method_func", FPTR(js_mark_method_func), JIT_IMPORT_VOID_PRESERVES},
    // D6.3.3/D7.2.2: strict marking re-finalizes capabilities and may
    // allocate `.name`/`.length`; NO_GC would hide that safepoint from MIR.
    {"js_mark_strict_func", FPTR(js_mark_strict_func), JIT_IMPORT_VOID_PRESERVES},
    {"js_mark_derived_constructor_func", FPTR(js_mark_derived_constructor_func), JIT_IMPORT_VOID_PRESERVES},
    {"js_set_formal_length", FPTR(js_set_formal_length), JIT_IMPORT_VOID_PRESERVES},
    {"js_get_prototype_of", FPTR(js_get_prototype_of)},
    {"js_reflect_construct", FPTR(js_reflect_construct)},
    {"js_reflect_own_keys", FPTR(js_reflect_own_keys)},
    {"js_reflect_set", FPTR(js_reflect_set)},
    {"js_reflect_define_property", FPTR(js_reflect_define_property)},
    {"js_reflect_delete_property", FPTR(js_reflect_delete_property)},
    {"js_reflect_set_prototype_of", FPTR(js_reflect_set_prototype_of)},
    {"js_object_set_prototype_of", FPTR(js_object_set_prototype_of)},
    {"js_reflect_prevent_extensions", FPTR(js_reflect_prevent_extensions)},
    {"js_reflect_apply", FPTR(js_reflect_apply)},
    {"js_reflect_get_with_receiver", FPTR(js_reflect_get_with_receiver)},
    {"js_reflect_get_prototype_of", FPTR(js_reflect_get_prototype_of)},
    {"js_reflect_is_extensible", FPTR(js_reflect_is_extensible)},
    {"js_reflect_get_own_property_descriptor", FPTR(js_reflect_get_own_property_descriptor)},

    {"js_array_is_array", FPTR(js_array_is_array)},
    {"js_to_string_val", FPTR(js_to_string_val)},
    // v9: Object extensions
    {"js_object_values", FPTR(js_object_values)},
    {"js_object_entries", FPTR(js_object_entries)},
    {"js_object_from_entries", FPTR(js_object_from_entries)},
    {"js_object_is", FPTR(js_object_is)},
    {"js_object_group_by", FPTR(js_object_group_by)},
    {"js_map_group_by", FPTR(js_map_group_by)},
    {"js_object_assign", FPTR(js_object_assign)},

    {"js_has_own_property", FPTR(js_has_own_property)},
    {"js_object_has_own", FPTR(js_object_has_own)},
    {"js_object_freeze", FPTR(js_object_freeze)},
    {"js_object_is_frozen", FPTR(js_object_is_frozen)},
    {"js_number_is_integer", FPTR(js_number_is_integer)},
    {"js_number_is_finite", FPTR(js_number_is_finite)},
    {"js_number_is_nan", FPTR(js_number_is_nan)},
    {"js_number_is_safe_integer", FPTR(js_number_is_safe_integer)},
    // v9: Array.from, JSON, delete
    {"js_array_from", FPTR(js_array_from)},
    {"js_array_from_with_mapper_this", FPTR(js_array_from_with_mapper_this)},
    {"js_json_parse", FPTR(js_json_parse)},
    {"js_json_parse_full", FPTR(js_json_parse_full)},
    {"js_json_stringify", FPTR(js_json_stringify)},
    {"js_json_stringify_full", FPTR(js_json_stringify_full)},
    {"js_delete_property", FPTR(js_delete_property)},
    // timing
    {"js_performance_now", FPTR(js_performance_now)},
    {"js_date_now", FPTR(js_date_now)},
    {"js_date_now_string", FPTR(js_date_now_string)},
    {"js_date_new", FPTR(js_date_new)},
    {"js_date_new_from", FPTR(js_date_new_from)},
    {"js_date_utc", FPTR(js_date_utc)},
    {"js_date_method", FPTR(js_date_method)},
    {"js_date_setter", FPTR(js_date_setter)},
    {"js_date_new_multi", FPTR(js_date_new_multi)},
    {"js_date_parse", FPTR(js_date_parse)},
    {"js_map_collection_new", FPTR(js_map_collection_new)},
    {"js_map_collection_new_from", FPTR(js_map_collection_new_from)},
    {"js_set_collection_new", FPTR(js_set_collection_new)},
    {"js_set_collection_new_from", FPTR(js_set_collection_new_from)},
    // shims
    // typed arrays
    {"js_typed_array_get", FPTR(js_typed_array_get)},
    {"js_typed_array_set", FPTR(js_typed_array_set)},
    // This direct Number store can allocate a copy-on-write backing buffer,
    // but cannot run guest code or publish an error Item. Keep its receiver
    // rooted across the call and preserve the native Number ABI lanes.
    {"js_typed_array_length", FPTR(js_typed_array_length), JIT_IMPORT_RAW_SCALAR_PRESERVES},
    // T12-5: length and backing storage stay per-access because resize/detach
    // can change both. Element kind is fixed for a typed-array identity, so
    // only that scalar observation may cross an effect-bounded loop.
    {"js_typed_array_element_type", FPTR(js_typed_array_element_type),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES |
      JIT_IMPORT_ARGS_BORROWED_AUDITED |
      JIT_IMPORT_LOOP_STABLE_SCALAR,
      JIT_EXCEPTION_PRESERVES, 0}},
    {"js_is_typed_array", FPTR(js_is_typed_array), JIT_IMPORT_RAW_SCALAR_PRESERVES},
    {"js_get_typed_array_ptr", FPTR(js_get_typed_array_ptr)},
    {"js_typed_array_current_data_ptr", FPTR(js_typed_array_current_data_ptr)},
    // One no-GC leaf validates kind, live bounds, and the current backing
    // pointer. Its raw result is consumed immediately before any safepoint.
    {"js_typed_array_prepare_write_ptr", FPTR(js_typed_array_prepare_write_ptr)},
    {"js_typed_array_construct", FPTR(js_typed_array_construct)},
    {"js_arraybuffer_construct_resizable", FPTR(js_arraybuffer_construct_resizable)},
    {"js_dataview_new", FPTR(js_dataview_new)},
    // SharedArrayBuffer
    {"js_sharedarraybuffer_construct_with_options", FPTR(js_sharedarraybuffer_construct_with_options)},
#endif // LAMBDA_NO_JS
    {"lambda_active_module_var_store", FPTR(lambda_active_module_var_store),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR) |
      JIT_ARG_CLASS(1, JIT_VALUE_BOXED_ITEM),
      JIT_IMPORT_NUMBER_STACK_PRESERVES,
      JIT_EXCEPTION_PRESERVES,
      JIT_ARG_EFFECT(0, JIT_ARG_BORROWED) |
      JIT_ARG_EFFECT(1, JIT_ARG_PERSISTENT_STORE)}},
    {"lambda_active_module_var_at", FPTR(lambda_active_module_var_at),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_NON_GC_SCALAR),
      JIT_IMPORT_RESULT_SCALAR_STABLE | JIT_IMPORT_NUMBER_STACK_PRESERVES,
      JIT_EXCEPTION_PRESERVES,
      JIT_ARG_EFFECT(0, JIT_ARG_BORROWED)}},
#ifndef LAMBDA_NO_JS
    {"js_register_global_var_module_binding", FPTR(js_register_global_var_module_binding), JIT_IMPORT_VOID_PRESERVES},
    // v12: Language features

    {"js_encodeURIComponent", FPTR(js_encodeURIComponent)},
    {"js_decodeURIComponent", FPTR(js_decodeURIComponent)},
    {"js_encodeURI", FPTR(js_encodeURI)},
    {"js_decodeURI", FPTR(js_decodeURI)},
    {"js_unescape", FPTR(js_unescape)},
    {"js_escape", FPTR(js_escape)},
    {"js_atob", FPTR(js_atob)},
    {"js_btoa", FPTR(js_btoa)},
    {"js_get_global_this", FPTR(js_get_global_this)},
    {"js_get_global_property", FPTR(js_get_global_property)},
    {"js_get_global_builtin_fn_by_id", FPTR(js_get_global_builtin_fn_by_id)},


    {"js_get_with_binding_or_fallback", FPTR(js_get_with_binding_or_fallback)},
    {"js_get_last_with_binding_base_or_undefined", FPTR(js_get_last_with_binding_base_or_undefined)},
    {"js_probe_with_binding", FPTR(js_probe_with_binding)},
    {"js_set_last_with_binding_if_valid", FPTR(js_set_last_with_binding_if_valid)},
    {"js_set_with_binding_base", FPTR(js_set_with_binding_base)},
    {"js_delete_identifier_with_binding", FPTR(js_delete_identifier_with_binding)},
    {"js_global_binding_exists", FPTR(js_global_binding_exists), JIT_IMPORT_RAW_SCALAR_PRESERVES},
    {"js_set_global_property", FPTR(js_set_global_property)},







    {"js_private_key_for_class", FPTR(js_private_key_for_class)},

    {"js_private_field_define", FPTR(js_private_field_define)},
    {"js_global_lexical_declare_module_slot", FPTR(js_global_lexical_declare_module_slot), JIT_IMPORT_VOID_PRESERVES},
    {"js_evalscript_check_global_lex_decl", FPTR(js_evalscript_check_global_lex_decl)},

    {"js_symbol_create", FPTR(js_symbol_create)},
    {"js_symbol_for", FPTR(js_symbol_for)},
    {"js_symbol_key_for", FPTR(js_symbol_key_for)},
    {"js_symbol_well_known", FPTR(js_symbol_well_known)},
    // v12: DOM extensions
    {"dom_classlist_get_property", FPTR(dom_classlist_get_property)},
    {"dom_dataset_get_property", FPTR(dom_dataset_get_property)},
    {"dom_dataset_set_property", FPTR(dom_dataset_set_property)},
    {"dom_location_get_property", FPTR(dom_location_get_property)},
    // v14: Generator runtime
    {"js_gen_park", FPTR(js_gen_park)},
    {"js_await_park", FPTR(js_await_park)},
    // Generator and async bodies park in place at each yield/await (RA1).
    {"activation_suspend", FPTR(activation_suspend)},
    {"js_gen_is_return_signal", FPTR(js_gen_is_return_signal), JIT_IMPORT_RAW_SCALAR_PRESERVES},
    {"js_gen_return_signal_value", FPTR(js_gen_return_signal_value)},
    {"js_gen_throw_signal", FPTR(js_gen_throw_signal)},
    {"js_gen_is_throw_signal", FPTR(js_gen_is_throw_signal), JIT_IMPORT_RAW_SCALAR_PRESERVES},
    {"js_gen_throw_signal_value", FPTR(js_gen_throw_signal_value)},
    {"js_iterable_to_array", FPTR(js_iterable_to_array)},
    // v29: Lazy iterator protocol for for-of
    {"js_get_iterator", FPTR(js_get_iterator)},
    {"js_get_async_iterator", FPTR(js_get_async_iterator)},
    {"js_get_iterator_lazy", FPTR(js_get_iterator_lazy)},
    {"js_iterator_step", FPTR(js_iterator_step)},
    {"js_async_iterator_step_result", FPTR(js_async_iterator_step_result)},
    {"js_iterator_result_done", FPTR(js_iterator_result_done)},
    {"js_iterator_result_value", FPTR(js_iterator_result_value)},
    {"js_async_iterator_close_result", FPTR(js_async_iterator_close_result),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM), JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"js_async_iterator_record_close_result", FPTR(js_async_iterator_record_close_result),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_BOXED_ITEM,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM), JIT_IMPORT_RESULT_SCALAR_STABLE}},
    {"js_async_iterator_close_needs_await", FPTR(js_async_iterator_close_needs_await),
     {JIT_EFFECT_NO_GC, JIT_REENTRY_NO, JIT_VALUE_NON_GC_SCALAR,
      JIT_ARG_CLASS(0, JIT_VALUE_BOXED_ITEM), 0, JIT_EXCEPTION_PRESERVES}},
    {"js_iterator_close", FPTR(js_iterator_close)},
    {"js_iterator_collect_rest", FPTR(js_iterator_collect_rest)},
    // v14: Promise runtime
    {"js_promise_create", FPTR(js_promise_create)},
    {"js_promise_resolve", FPTR(js_promise_resolve)},
    {"js_promise_reject", FPTR(js_promise_reject)},
    {"js_setTimeout", FPTR(js_setTimeout)},
    {"js_setInterval", FPTR(js_setInterval)},
    {"js_clearTimeout", FPTR(js_clearTimeout), JIT_IMPORT_VOID_PRESERVES},
    {"js_clearInterval", FPTR(js_clearInterval), JIT_IMPORT_VOID_PRESERVES},
    {"js_setImmediate", FPTR(js_setImmediate)},
    {"js_setImmediate_with_args", FPTR(js_setImmediate_with_args)},
    {"js_clearImmediate", FPTR(js_clearImmediate), JIT_IMPORT_VOID_PRESERVES},
    {"js_requestAnimationFrame", FPTR(js_requestAnimationFrame)},
    {"js_cancelAnimationFrame", FPTR(js_cancelAnimationFrame), JIT_IMPORT_VOID_PRESERVES},
    {"js_structuredClone", FPTR(js_structuredClone)},
    {"js_event_loop_init", FPTR(js_event_loop_init), JIT_IMPORT_VOID_PRESERVES},
    {"js_event_loop_drain", FPTR(js_event_loop_drain), JIT_IMPORT_RAW_SCALAR_PRESERVES},
    {"js_microtask_enqueue", FPTR(js_microtask_enqueue), JIT_IMPORT_VOID_PRESERVES},
    // v30: XMLHttpRequest
    {"js_xhr_new", FPTR(js_xhr_new)},
    // Phase 8C: Image() constructor — `new Image(w?, h?)` creates <img>
    {"js_image_construct", FPTR(js_image_construct)},
    // v14: ES Module runtime
    {"js_module_get", FPTR(js_module_get)},
    {"js_get_active_module_namespace", FPTR(js_get_active_module_namespace)},
    {"js_get_import_meta", FPTR(js_get_import_meta)},
    // Js57 P3 (Track B2): live binding for self-imported defaults
    // Js57 P5: TLA awaited-target tracking for dynamic-import wait chains
    {"js_module_get_awaited_target", FPTR(js_module_get_awaited_target)},
    {"js_module_inherit_awaited_target", FPTR(js_module_inherit_awaited_target), JIT_IMPORT_VOID_PRESERVES},
    // Js57 P7d: per-module TLA evaluation tracking
    {"js_module_needs_async_settle", FPTR(js_module_needs_async_settle), JIT_IMPORT_RAW_SCALAR_PRESERVES},
    {"js_module_register_async_parent", FPTR(js_module_register_async_parent), JIT_IMPORT_VOID_PRESERVES},
    {"js_module_pending_async_deps", FPTR(js_module_pending_async_deps), JIT_IMPORT_RAW_SCALAR_PRESERVES},
    {"js_module_complete_tla_body", FPTR(js_module_complete_tla_body), JIT_IMPORT_VOID_PRESERVES},
    // CJS require() support
    {"js_require", FPTR(js_require)},
    // Dynamic import() support
    {"js_dynamic_import", FPTR(js_dynamic_import)},
    // v15: fetch API
    {"js_fetch", FPTR(js_fetch)},
    // Phase 3: Promise.withResolvers
    {"js_await_sync", FPTR(js_await_sync)},
    // Phase 6: Async state machine runtime
    {"js_async_start", FPTR(js_async_start)},
    {"js_async_get_promise", FPTR(js_async_get_promise)},
    // Phase 3: TextEncoder / TextDecoder
    {"js_text_encoder_new", FPTR(js_text_encoder_new)},
    {"js_text_decoder_new", FPTR(js_text_decoder_new)},
    {"js_offscreen_canvas_new", FPTR(js_offscreen_canvas_new)},
    // Phase 3: WeakMap / WeakSet (aliased to Map/Set)
    {"js_weakmap_new", FPTR(js_weakmap_new)},
    {"js_weakset_new", FPTR(js_weakset_new)},
    {"js_weakmap_new_with_iter", FPTR(js_weakmap_new_with_iter)},
    {"js_weakset_new_with_iter", FPTR(js_weakset_new_with_iter)},
    // Proxy
    {"js_proxy_new", FPTR(js_proxy_new)},
    {"js_proxy_revocable", FPTR(js_proxy_revocable)},
    // prototype chain
    {"js_set_prototype", FPTR(js_set_prototype), JIT_IMPORT_VOID_PRESERVES},

    {"js_mark_non_enumerable", FPTR(js_mark_non_enumerable), JIT_IMPORT_VOID_PRESERVES},
    {"js_mark_non_writable", FPTR(js_mark_non_writable), JIT_IMPORT_VOID_PRESERVES},
    {"js_mark_all_non_enumerable", FPTR(js_mark_all_non_enumerable), JIT_IMPORT_VOID_PRESERVES},
    {"js_new_number_checked", FPTR(js_new_number_checked)},
    {"js_new_boolean_wrapper", FPTR(js_new_boolean_wrapper)},
    {"js_new_string_wrapper", FPTR(js_new_string_wrapper)},
#endif // LAMBDA_NO_JS


#ifdef LAMBDA_BASH
    // ========================================================================
    // Bash runtime functions
    // ========================================================================
    // type conversion
    {"bash_to_int", FPTR(bash_to_int)},
    {"bash_to_int_val", FPTR(bash_to_int_val)},
    {"bash_arith_eval_value", FPTR(bash_arith_eval_value)},
    {"bash_to_string", FPTR(bash_to_string)},
    {"bash_is_truthy", FPTR(bash_is_truthy)},
    {"bash_exit_code", FPTR(bash_exit_code)},
    {"bash_from_exit_code", FPTR(bash_from_exit_code)},
    // arithmetic
    {"bash_add", FPTR(bash_add)},
    {"bash_subtract", FPTR(bash_subtract)},
    {"bash_multiply", FPTR(bash_multiply)},
    {"bash_divide", FPTR(bash_divide)},
    {"bash_modulo", FPTR(bash_modulo)},
    {"bash_power", FPTR(bash_power)},
    {"bash_negate", FPTR(bash_negate)},
    // bitwise
    {"bash_bit_and", FPTR(bash_bit_and)},
    {"bash_bit_or", FPTR(bash_bit_or)},
    {"bash_bit_xor", FPTR(bash_bit_xor)},
    {"bash_bit_not", FPTR(bash_bit_not)},
    {"bash_lshift", FPTR(bash_lshift)},
    {"bash_rshift", FPTR(bash_rshift)},
    // arithmetic comparison
    {"bash_arith_eq", FPTR(bash_arith_eq)},
    {"bash_arith_ne", FPTR(bash_arith_ne)},
    {"bash_arith_lt", FPTR(bash_arith_lt)},
    {"bash_arith_le", FPTR(bash_arith_le)},
    {"bash_arith_gt", FPTR(bash_arith_gt)},
    {"bash_arith_ge", FPTR(bash_arith_ge)},
    {"bash_logical_not", FPTR(bash_logical_not)},
    // runtime arithmetic evaluator
    {"bash_arith_eval_string", FPTR(bash_arith_eval_string)},
    // redirection engine
    {"bash_io_push", FPTR(bash_io_push)},
    {"bash_io_pop", FPTR(bash_io_pop)},
    {"bash_redir_stderr_to_stdout", FPTR(bash_redir_stderr_to_stdout)},
    {"bash_redir_stderr_to_null", FPTR(bash_redir_stderr_to_null)},
    {"bash_redir_stderr_to_file", FPTR(bash_redir_stderr_to_file)},
    {"bash_redir_stderr_restore", FPTR(bash_redir_stderr_restore)},
    // test operators
    {"bash_test_eq", FPTR(bash_test_eq)},
    {"bash_test_ne", FPTR(bash_test_ne)},
    {"bash_test_gt", FPTR(bash_test_gt)},
    {"bash_test_ge", FPTR(bash_test_ge)},
    {"bash_test_lt", FPTR(bash_test_lt)},
    {"bash_test_le", FPTR(bash_test_le)},
    {"bash_test_str_eq", FPTR(bash_test_str_eq)},
    {"bash_test_str_eq_noescape", FPTR(bash_test_str_eq_noescape)},
    {"bash_test_str_eq_literal", FPTR(bash_test_str_eq_literal)},
    {"bash_test_str_ne_literal", FPTR(bash_test_str_ne_literal)},
    {"bash_str_eq", FPTR(bash_str_eq)},
    {"bash_test_str_ne", FPTR(bash_test_str_ne)},
    {"bash_test_str_lt", FPTR(bash_test_str_lt)},
    {"bash_test_str_gt", FPTR(bash_test_str_gt)},
    {"bash_test_z", FPTR(bash_test_z)},
    {"bash_test_n", FPTR(bash_test_n)},
    {"bash_test_f", FPTR(bash_test_f)},
    {"bash_test_d", FPTR(bash_test_d)},
    {"bash_test_e", FPTR(bash_test_e)},
    {"bash_test_r", FPTR(bash_test_r)},
    {"bash_test_w", FPTR(bash_test_w)},
    {"bash_test_x", FPTR(bash_test_x)},
    {"bash_test_s", FPTR(bash_test_s)},
    {"bash_test_l", FPTR(bash_test_l)},
    {"bash_test_regex", FPTR(bash_test_regex)},
    {"bash_test_glob", FPTR(bash_test_glob)},
    {"bash_glob_quote_str", FPTR(bash_glob_quote_str)},
    // string operations
    {"bash_string_length", FPTR(bash_string_length)},
    {"bash_string_concat", FPTR(bash_string_concat)},
    {"bash_var_append", FPTR(bash_var_append)},
    {"bash_string_substring", FPTR(bash_string_substring)},
    {"bash_string_trim_prefix", FPTR(bash_string_trim_prefix)},
    {"bash_string_trim_suffix", FPTR(bash_string_trim_suffix)},
    {"bash_string_replace", FPTR(bash_string_replace)},
    {"bash_string_upper", FPTR(bash_string_upper)},
    {"bash_string_lower", FPTR(bash_string_lower)},
    // parameter expansion
    {"bash_expand_default", FPTR(bash_expand_default)},
    {"bash_expand_assign_default", FPTR(bash_expand_assign_default)},
    {"bash_expand_alt", FPTR(bash_expand_alt)},
    {"bash_expand_error", FPTR(bash_expand_error)},
    {"bash_expand_default_nocolon", FPTR(bash_expand_default_nocolon)},
    {"bash_expand_assign_default_nocolon", FPTR(bash_expand_assign_default_nocolon)},
    {"bash_expand_alt_nocolon", FPTR(bash_expand_alt_nocolon)},
    {"bash_expand_error_nocolon", FPTR(bash_expand_error_nocolon)},
    {"bash_expand_trim_prefix", FPTR(bash_expand_trim_prefix)},
    {"bash_expand_trim_prefix_long", FPTR(bash_expand_trim_prefix_long)},
    {"bash_expand_trim_suffix", FPTR(bash_expand_trim_suffix)},
    {"bash_expand_trim_suffix_long", FPTR(bash_expand_trim_suffix_long)},
    {"bash_expand_replace", FPTR(bash_expand_replace)},
    {"bash_expand_replace_all", FPTR(bash_expand_replace_all)},
    {"bash_expand_replace_prefix", FPTR(bash_expand_replace_prefix)},
    {"bash_expand_replace_suffix", FPTR(bash_expand_replace_suffix)},
    {"bash_expand_substring", FPTR(bash_expand_substring)},
    {"bash_expand_upper_first", FPTR(bash_expand_upper_first)},
    {"bash_expand_upper_all", FPTR(bash_expand_upper_all)},
    {"bash_expand_lower_first", FPTR(bash_expand_lower_first)},
    {"bash_expand_lower_all", FPTR(bash_expand_lower_all)},
    {"bash_expand_toggle_first", FPTR(bash_expand_toggle_first)},
    {"bash_expand_toggle_all", FPTR(bash_expand_toggle_all)},
    {"bash_array_casemod", FPTR(bash_array_casemod)},
    {"bash_expand_indirect", FPTR(bash_expand_indirect)},
    {"bash_expand_prefix_names", FPTR(bash_expand_prefix_names)},
    {"bash_procsub_in", FPTR(bash_procsub_in)},
    {"bash_procsub_out", FPTR(bash_procsub_out)},
    {"bash_procsub_wait_all", FPTR(bash_procsub_wait_all)},
    // array operations
    {"bash_int_to_item", FPTR(bash_int_to_item)},
    {"bash_array_new", FPTR(bash_array_new)},
    {"bash_ensure_array", FPTR(bash_ensure_array)},
    {"bash_array_set", FPTR(bash_array_set)},
    {"bash_array_get", FPTR(bash_array_get)},
    {"bash_array_append", FPTR(bash_array_append)},
    {"bash_array_concat", FPTR(bash_array_concat)},
    {"bash_array_concat_positional", FPTR(bash_array_concat_positional)},
    {"bash_array_elem_append", FPTR(bash_array_elem_append)},
    {"bash_array_length", FPTR(bash_array_length)},
    {"bash_array_count", FPTR(bash_array_count)},
    {"bash_array_all", FPTR(bash_array_all)},
    {"bash_array_unset", FPTR(bash_array_unset)},
    {"bash_array_slice", FPTR(bash_array_slice)},
    // associative array operations
    {"bash_assoc_new", FPTR(bash_assoc_new)},
    {"bash_ensure_assoc", FPTR(bash_ensure_assoc)},
    {"bash_assoc_set", FPTR(bash_assoc_set)},
    {"bash_assoc_init_word", FPTR(bash_assoc_init_word)},
    {"bash_array_init_word", FPTR(bash_array_init_word)},
    {"bash_assoc_get", FPTR(bash_assoc_get)},
    {"bash_assoc_keys", FPTR(bash_assoc_keys)},
    {"bash_assoc_values", FPTR(bash_assoc_values)},
    {"bash_assoc_unset", FPTR(bash_assoc_unset)},
    {"bash_assoc_length", FPTR(bash_assoc_length)},
    {"bash_assoc_count", FPTR(bash_assoc_count)},
    // variable attributes
    {"bash_declare_var", FPTR(bash_declare_var)},
    {"bash_declare_local_var", FPTR(bash_declare_local_var)},
    {"bash_declare_nameref", FPTR(bash_declare_nameref)},
    {"bash_declare_local_nameref", FPTR(bash_declare_local_nameref)},
    {"bash_get_var_attrs", FPTR(bash_get_var_attrs)},
    {"bash_is_assoc", FPTR(bash_is_assoc)},
    {"bash_declare_print_var", FPTR(bash_declare_print_var)},
    {"bash_builtin_set_dump", FPTR(bash_builtin_set_dump)},
    // variable scope
    {"bash_set_var", FPTR(bash_set_var)},
    {"bash_restore_var_if_not_posix", FPTR(bash_restore_var_if_not_posix)},
    {"bash_set_cmd_env_var", FPTR(bash_set_cmd_env_var)},
    {"bash_restore_cmd_env_var", FPTR(bash_restore_cmd_env_var)},
    {"bash_get_var", FPTR(bash_get_var)},
    {"bash_set_local_var", FPTR(bash_set_local_var)},
    {"bash_export_var", FPTR(bash_export_var)},
    {"bash_unset_var", FPTR(bash_unset_var)},
    {"bash_set_positional", FPTR(bash_set_positional)},
    {"bash_push_positional", FPTR(bash_push_positional)},
    {"bash_pop_positional", FPTR(bash_pop_positional)},
    {"bash_get_positional", FPTR(bash_get_positional)},
    {"bash_get_arg_count", FPTR(bash_get_arg_count)},
    {"bash_get_all_args", FPTR(bash_get_all_args)},
    {"bash_get_all_args_string", FPTR(bash_get_all_args_string)},
    {"bash_get_positional_array", FPTR(bash_get_positional_array)},
    {"bash_positional_slice", FPTR(bash_positional_slice)},
    {"bash_positional_slice_array", FPTR(bash_positional_slice_array)},
    {"bash_shift_args", FPTR(bash_shift_args)},
    {"bash_arg_builder_start", FPTR(bash_arg_builder_start)},
    {"bash_arg_builder_push", FPTR(bash_arg_builder_push)},
    {"bash_arg_builder_push_at", FPTR(bash_arg_builder_push_at)},
    {"bash_arg_builder_push_default_at", FPTR(bash_arg_builder_push_default_at)},
    {"bash_arg_builder_push_default_star", FPTR(bash_arg_builder_push_default_star)},
    {"bash_arg_builder_push_array", FPTR(bash_arg_builder_push_array)},
    {"bash_arg_builder_get_ptr", FPTR(bash_arg_builder_get_ptr)},
    {"bash_arg_builder_get_count", FPTR(bash_arg_builder_get_count)},
    {"bash_get_exit_code", FPTR(bash_get_exit_code)},
    {"bash_set_exit_code", FPTR(bash_set_exit_code)},
    {"bash_save_exit_code", FPTR(bash_save_exit_code)},
    {"bash_restore_exit_code", FPTR(bash_restore_exit_code)},
    {"bash_negate_exit_code", FPTR(bash_negate_exit_code)},
    {"bash_return_with_code", FPTR(bash_return_with_code)},
    {"bash_get_script_name", FPTR(bash_get_script_name)},
    {"bash_set_script_name", FPTR(bash_set_script_name)},
    {"bash_get_pid", FPTR(bash_get_pid)},
    {"bash_get_last_bg_pid", FPTR(bash_get_last_bg_pid)},
    {"bash_get_shell_flags", FPTR(bash_get_shell_flags)},
    {"bash_get_lineno", FPTR(bash_get_lineno)},
    {"bash_set_lineno", FPTR(bash_set_lineno)},
    {"bash_set_command", FPTR(bash_set_command)},
    {"bash_set_arith_context", FPTR(bash_set_arith_context)},
    {"bash_get_funcname", FPTR(bash_get_funcname)},
    {"bash_get_funcname_count", FPTR(bash_get_funcname_count)},
    {"bash_get_bash_source", FPTR(bash_get_bash_source)},
    {"bash_get_bash_lineno", FPTR(bash_get_bash_lineno)},
    {"bash_get_bash_source_count", FPTR(bash_get_bash_source_count)},
    {"bash_get_bash_lineno_count", FPTR(bash_get_bash_lineno_count)},
    {"bash_push_funcname", FPTR(bash_push_funcname)},
    {"bash_pop_funcname", FPTR(bash_pop_funcname)},
    {"bash_get_funcname_all", FPTR(bash_get_funcname_all)},
    {"bash_push_argv_frame", FPTR(bash_push_argv_frame)},
    {"bash_pop_bash_argv", FPTR(bash_pop_bash_argv)},
    {"bash_get_bash_argv", FPTR(bash_get_bash_argv)},
    {"bash_get_bash_argv_count", FPTR(bash_get_bash_argv_count)},
    {"bash_get_bash_argv_all", FPTR(bash_get_bash_argv_all)},
    {"bash_get_bash_argc", FPTR(bash_get_bash_argc)},
    {"bash_get_bash_argc_count", FPTR(bash_get_bash_argc_count)},
    {"bash_push_source", FPTR(bash_push_source)},
    {"bash_pop_source", FPTR(bash_pop_source)},
    {"bash_push_call_frame", FPTR(bash_push_call_frame)},
    {"bash_pop_call_frame", FPTR(bash_pop_call_frame)},
    // output capture
    {"bash_begin_capture", FPTR(bash_begin_capture)},
    {"bash_end_capture", FPTR(bash_end_capture)},
    {"bash_end_capture_raw", FPTR(bash_end_capture_raw)},
    {"bash_cmd_sub_word_split", FPTR(bash_cmd_sub_word_split)},
    {"bash_cmd_sub_enter", FPTR(bash_cmd_sub_enter)},
    {"bash_cmd_sub_exit", FPTR(bash_cmd_sub_exit)},
    {"bash_raw_write", FPTR(bash_raw_write)},
    {"bash_write_heredoc", FPTR(bash_write_heredoc)},
    {"bash_write_stderr", FPTR(bash_write_stderr)},
    {"bash_raw_putc", FPTR(bash_raw_putc)},
    // error formatting (Module 4)
    {"bash_errmsg", FPTR(bash_errmsg)},
    {"bash_errmsg_at", FPTR(bash_errmsg_at)},
    {"bash_err_readonly", FPTR(bash_err_readonly)},
    {"bash_err_bad_substitution", FPTR(bash_err_bad_substitution)},
    {"bash_err_unbound_variable", FPTR(bash_err_unbound_variable)},
    {"bash_err_not_found", FPTR(bash_err_not_found)},
    {"bash_err_syntax", FPTR(bash_err_syntax)},
    {"bash_err_numeric_arg", FPTR(bash_err_numeric_arg)},
    {"bash_err_invalid_option", FPTR(bash_err_invalid_option)},
    {"bash_err_too_many_args", FPTR(bash_err_too_many_args)},
    {"bash_err_not_valid_identifier", FPTR(bash_err_not_valid_identifier)},
    {"bash_err_ambiguous_redirect", FPTR(bash_err_ambiguous_redirect)},
    {"bash_err_division_by_zero", FPTR(bash_err_division_by_zero)},
    {"bash_err_unset_readonly", FPTR(bash_err_unset_readonly)},
    {"bash_err_circular_nameref", FPTR(bash_err_circular_nameref)},
    {"bash_err_declare_not_found", FPTR(bash_err_declare_not_found)},
    {"bash_err_no_such_file", FPTR(bash_err_no_such_file)},
    {"bash_err_param_not_set", FPTR(bash_err_param_not_set)},
    // pipeline stdin item passing
    {"bash_set_stdin_item", FPTR(bash_set_stdin_item)},
    {"bash_get_stdin_item", FPTR(bash_get_stdin_item)},
    {"bash_clear_stdin_item", FPTR(bash_clear_stdin_item)},
    {"bash_stdin_item_is_set", FPTR(bash_stdin_item_is_set)},
    // file redirections
    {"bash_redirect_write", FPTR(bash_redirect_write)},
    {"bash_redirect_append", FPTR(bash_redirect_append)},
    {"bash_redirect_read", FPTR(bash_redirect_read)},
    // external command execution
    {"bash_exec_external", FPTR(bash_exec_external)},
    {"bash_exec_cmd_with_array", FPTR(bash_exec_cmd_with_array)},
    // expansions (tilde, glob, brace)
    {"bash_expand_tilde", FPTR(bash_expand_tilde)},
    {"bash_expand_tilde_assign", FPTR(bash_expand_tilde_assign)},
    {"bash_expand_tilde_assign_arg", FPTR(bash_expand_tilde_assign_arg)},
    {"bash_glob_expand", FPTR(bash_glob_expand)},
    {"bash_expand_brace", FPTR(bash_expand_brace)},
    {"bash_words_split_into", FPTR(bash_words_split_into)},
    {"bash_ifs_split_into", FPTR(bash_ifs_split_into)},
    {"bash_ifs_split_default_at", FPTR(bash_ifs_split_default_at)},
    {"bash_ifs_split_default_star", FPTR(bash_ifs_split_default_star)},
    // word expansion (Module 1)
    {"bash_word_split", FPTR(bash_word_split)},
    {"bash_word_split_into", FPTR(bash_word_split_into)},
    {"bash_quote_remove", FPTR(bash_quote_remove)},
    {"bash_process_ansi_escapes", FPTR(bash_process_ansi_escapes)},
    {"bash_expand_word", FPTR(bash_expand_word)},
    {"bash_set_positional_from_array", FPTR(bash_set_positional_from_array)},
    // scope lifecycle
    {"bash_scope_push", FPTR(bash_scope_push)},
    {"bash_scope_pop", FPTR(bash_scope_pop)},
    {"bash_scope_push_subshell", FPTR(bash_scope_push_subshell)},
    {"bash_scope_pop_subshell", FPTR(bash_scope_pop_subshell)},
    {"bash_reset_errexit", FPTR(bash_reset_errexit)},
    {"bash_comsub_reset_errexit", FPTR(bash_comsub_reset_errexit)},
    // built-in commands
    {"bash_builtin_echo", FPTR(bash_builtin_echo)},
    {"bash_builtin_printf", FPTR(bash_builtin_printf)},
    {"bash_process_escapes", FPTR(bash_process_escapes)},
    {"bash_builtin_let", FPTR(bash_builtin_let)},
    {"bash_builtin_type", FPTR(bash_builtin_type)},
    {"bash_builtin_command", FPTR(bash_builtin_command)},
    {"bash_builtin_test", FPTR(bash_builtin_test)},
    {"bash_builtin_true", FPTR(bash_builtin_true)},
    {"bash_builtin_false", FPTR(bash_builtin_false)},
    {"bash_builtin_exit", FPTR(bash_builtin_exit)},
    {"bash_builtin_return", FPTR(bash_builtin_return)},
    {"bash_builtin_read", FPTR(bash_builtin_read)},
    {"bash_builtin_shift", FPTR(bash_builtin_shift)},
    {"bash_builtin_local", FPTR(bash_builtin_local)},
    {"bash_builtin_export", FPTR(bash_builtin_export)},
    {"bash_builtin_unset", FPTR(bash_builtin_unset)},
    {"bash_builtin_cd", FPTR(bash_builtin_cd)},
    {"bash_builtin_pwd", FPTR(bash_builtin_pwd)},
    {"bash_builtin_pushd", FPTR(bash_builtin_pushd)},
    {"bash_builtin_popd", FPTR(bash_builtin_popd)},
    {"bash_builtin_dirs", FPTR(bash_builtin_dirs)},
    {"bash_builtin_getopts", FPTR(bash_builtin_getopts)},
    {"bash_dirstack_get", FPTR(bash_dirstack_get)},
    {"bash_dirstack_total", FPTR(bash_dirstack_total)},
    {"bash_builtin_caller", FPTR(bash_builtin_caller)},
    // pipeline builtins
    {"bash_builtin_cat", FPTR(bash_builtin_cat)},
    {"bash_builtin_wc", FPTR(bash_builtin_wc)},
    {"bash_builtin_head", FPTR(bash_builtin_head)},
    {"bash_builtin_tail", FPTR(bash_builtin_tail)},
    {"bash_builtin_grep", FPTR(bash_builtin_grep)},
    {"bash_builtin_sort", FPTR(bash_builtin_sort)},
    {"bash_builtin_tr", FPTR(bash_builtin_tr)},
    {"bash_builtin_cut", FPTR(bash_builtin_cut)},
    // runtime init/cleanup
    {"bash_runtime_init", FPTR(bash_runtime_init)},
    {"bash_runtime_cleanup", FPTR(bash_runtime_cleanup)},
    // environment variable integration
    {"bash_env_import", FPTR(bash_env_import)},
    {"bash_env_sync_export", FPTR(bash_env_sync_export)},
    // script sourcing
    {"bash_source_file", FPTR(bash_source_file)},
    // runtime function registry
    {"bash_register_rt_func", FPTR(bash_register_rt_func)},
    {"bash_register_rt_func_with_source", FPTR(bash_register_rt_func_with_source)},
    {"bash_print_all_functions", FPTR(bash_print_all_functions)},
    {"bash_declare_print_func", FPTR(bash_declare_print_func)},
    {"bash_call_rt_func", FPTR(bash_call_rt_func)},
    {"bash_lookup_rt_func", FPTR(bash_lookup_rt_func)},
    // shell options
    {"bash_set_option", FPTR(bash_set_option)},
    {"bash_get_option_errexit", FPTR(bash_get_option_errexit)},
    {"bash_get_option_nounset", FPTR(bash_get_option_nounset)},
    {"bash_get_option_xtrace", FPTR(bash_get_option_xtrace)},
    {"bash_get_option_pipefail", FPTR(bash_get_option_pipefail)},
    {"bash_errexit_push", FPTR(bash_errexit_push)},
    {"bash_errexit_pop", FPTR(bash_errexit_pop)},
    {"bash_set_errexit_suppressed", FPTR(bash_set_errexit_suppressed)},
    {"bash_check_errexit", FPTR(bash_check_errexit)},
    // signal handling / trap (Phase 8)
    {"bash_trap_set", FPTR(bash_trap_set)},
    {"bash_trap_run_exit", FPTR(bash_trap_run_exit)},
    {"bash_trap_check", FPTR(bash_trap_check)},
    {"bash_run_debug_trap", FPTR(bash_run_debug_trap)},
    {"bash_run_return_trap", FPTR(bash_run_return_trap)},
    {"bash_eval_string", FPTR(bash_eval_string)},
    // exec engine (Module 8)
    {"bash_exec_builtin", FPTR(bash_exec_builtin)},
    {"bash_exec_redir_open", FPTR(bash_exec_redir_open)},
    {"bash_exec_redir_dup", FPTR(bash_exec_redir_dup)},
    {"bash_exec_redir_close", FPTR(bash_exec_redir_close)},
    {"bash_exec_redir_varfd", FPTR(bash_exec_redir_varfd)},
    {"bash_exec_subscript", FPTR(bash_exec_subscript)},
    {"bash_exec_init", FPTR(bash_exec_init)},
    {"bash_exec_cleanup", FPTR(bash_exec_cleanup)},
    // extended builtins (Module 9)
    {"bash_builtin_mapfile", FPTR(bash_builtin_mapfile)},
    {"bash_builtin_wait", FPTR(bash_builtin_wait)},
    {"bash_builtin_hash", FPTR(bash_builtin_hash)},
    {"bash_builtin_enable", FPTR(bash_builtin_enable)},
    {"bash_builtin_compgen", FPTR(bash_builtin_compgen)},
    {"bash_builtin_builtin", FPTR(bash_builtin_builtin)},
    {"bash_builtin_umask", FPTR(bash_builtin_umask)},
    {"bash_trap_print_all", FPTR(bash_trap_print_all)},
    {"bash_trap_print_one", FPTR(bash_trap_print_one)},
    // conditional engine (Module 10)
    {"bash_cond_regex", FPTR(bash_cond_regex)},
    {"bash_get_rematch", FPTR(bash_get_rematch)},
    {"bash_get_rematch_count", FPTR(bash_get_rematch_count)},
    {"bash_get_rematch_all", FPTR(bash_get_rematch_all)},
    {"bash_clear_rematch", FPTR(bash_clear_rematch)},
    // PIPESTATUS array
    {"bash_pipestatus_reset", FPTR(bash_pipestatus_reset)},
    {"bash_pipestatus_set", FPTR(bash_pipestatus_set)},
    {"bash_pipestatus_apply_simple", FPTR(bash_pipestatus_apply_simple)},
    {"bash_pipestatus_apply_pipefail", FPTR(bash_pipestatus_apply_pipefail)},
    {"bash_get_pipestatus", FPTR(bash_get_pipestatus)},
    {"bash_get_pipestatus_all", FPTR(bash_get_pipestatus_all)},
    {"bash_get_pipestatus_count_item", FPTR(bash_get_pipestatus_count_item)},
    {"bash_cond_pattern", FPTR(bash_cond_pattern)},
    {"bash_test_nt", FPTR(bash_test_nt)},
    {"bash_test_ot", FPTR(bash_test_ot)},
    {"bash_test_ef", FPTR(bash_test_ef)},
    {"bash_get_option_nocasematch", FPTR(bash_get_option_nocasematch)},
    {"bash_get_option_extglob", FPTR(bash_get_option_extglob)},
    // heredoc engine (Module 11)
    {"bash_heredoc_expand", FPTR(bash_heredoc_expand)},
    {"bash_herestring_expand", FPTR(bash_herestring_expand)},
    {"bash_append_newline", FPTR(bash_append_newline)},
    {"bash_heredoc_strip_tabs", FPTR(bash_heredoc_strip_tabs)},
    {"bash_set_heredoc_stdin", FPTR(bash_set_heredoc_stdin)},
    {"bash_get_heredoc_stdin", FPTR(bash_get_heredoc_stdin)},
    {"bash_clear_heredoc_stdin", FPTR(bash_clear_heredoc_stdin)},
#endif // LAMBDA_BASH

    // select() packs its variadic handles and named timeout at the call site,
    // so its registry row carries no entry point; generated code imports it.
    {"pn_select", FPTR(pn_select)},
    {"lambda_task_scope_enter", FPTR(lambda_task_scope_enter),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_RAW_NON_GC_POINTER, 0}},
    {"lambda_task_scope_current", FPTR(lambda_task_scope_current),
     {JIT_EFFECT_MAY_GC, JIT_REENTRY_UNKNOWN, JIT_VALUE_RAW_NON_GC_POINTER, 0}},
    {"lambda_task_scope_leave", FPTR(lambda_task_scope_leave)},
    {"lambda_task_scope_unwind", FPTR(lambda_task_scope_unwind)},
    {"lambda_task_start_function", FPTR(lambda_task_start_function)},
    {"lambda_task_start_thread", FPTR(lambda_task_start_thread)},
    {"lambda_task_start_function_scoped", FPTR(lambda_task_start_function_scoped)},
    {"lambda_task_start_document", FPTR(lambda_task_start_document)},

    // ========================================================================
    // imported unary boxed constraint bridge
    // ========================================================================
    {"fn_call_boxed_1_into", FPTR(fn_call_boxed_1_into)},
#ifndef LAMBDA_NO_JS
    {"js_call_export_0_into", FPTR(js_call_export_0_into)},
    {"js_call_export_1_into", FPTR(js_call_export_1_into)},
    {"js_call_export_2_into", FPTR(js_call_export_2_into)},
    {"js_call_export_3_into", FPTR(js_call_export_3_into)},
    {"js_call_export_4_into", FPTR(js_call_export_4_into)},
    {"js_call_export_5_into", FPTR(js_call_export_5_into)},
    {"js_call_export_6_into", FPTR(js_call_export_6_into)},
    {"js_call_export_7_into", FPTR(js_call_export_7_into)},
    {"js_call_export_8_into", FPTR(js_call_export_8_into)},
#endif // LAMBDA_NO_JS
    {"fn_call_into", FPTR(fn_call_into)},
    {"fn_call_borrowed_into", FPTR(fn_call_borrowed_into)},
    {"fn_call_borrowed_span_into", FPTR(fn_call_borrowed_span_into)},
    {"fn_call1_into", FPTR(fn_call1_into)},
    {"fn_call2_into", FPTR(fn_call2_into)},
    {"fn_call3_into", FPTR(fn_call3_into)},
    {"lambda_function_mark_mir_context_abi", FPTR(lambda_function_mark_mir_context_abi)},
    {"lambda_function_mark_lambda_boxed_function", FPTR(lambda_function_mark_lambda_boxed_function)},
    {"lambda_function_mark_lambda_boxed_procedure", FPTR(lambda_function_mark_lambda_boxed_procedure)},
    {"lambda_function_mark_mir_public_return_shape", FPTR(lambda_function_mark_mir_public_return_shape)},
    {"lambda_function_set_type", FPTR(lambda_function_set_type)},
    {"lambda_system_function_ref", FPTR(lambda_system_function_ref)},

    // ========================================================================
    // Template state store (reactive UI Phase 2)
    // ========================================================================
    {"tmpl_state_get", FPTR(tmpl_state_get)},
    {"tmpl_state_set", FPTR(tmpl_state_set)},
    {"tmpl_state_get_or_init", FPTR(tmpl_state_get_or_init)},
    {"tmpl_state_has", FPTR(tmpl_state_has)},

    // ========================================================================
    // Render map (reactive UI Phase 3 — observer-based reconciliation)
    // ========================================================================
    {"render_map_record", FPTR(render_map_record)},
    {"render_map_mark_dirty", FPTR(render_map_mark_dirty)},
    {"render_map_has_dirty", FPTR(render_map_has_dirty)},
    {"render_map_retransform", FPTR(render_map_retransform)},
    {"render_map_get_result", FPTR(render_map_get_result)},

    // ========================================================================
    // Edit bridge (reactive UI Phase 4 — MarkEditor integration)
    // ========================================================================
    {"edit_bridge_init", FPTR(edit_bridge_init)},
    {"edit_bridge_destroy", FPTR(edit_bridge_destroy)},
    {"edit_bridge_active", FPTR(edit_bridge_active)},
    {"edit_map_update", FPTR(edit_map_update)},
    {"edit_map_delete", FPTR(edit_map_delete)},
    {"edit_elmt_update_attr", FPTR(edit_elmt_update_attr)},
    {"edit_elmt_delete_attr", FPTR(edit_elmt_delete_attr)},
    {"edit_elmt_insert_child", FPTR(edit_elmt_insert_child)},
    {"edit_elmt_delete_child", FPTR(edit_elmt_delete_child)},
    {"edit_elmt_replace_child", FPTR(edit_elmt_replace_child)},
    {"edit_array_set", FPTR(edit_array_set)},
    {"edit_array_insert", FPTR(edit_array_insert)},
    {"edit_array_delete", FPTR(edit_array_delete)},
    {"edit_array_append", FPTR(edit_array_append)},
    {"edit_commit", FPTR(edit_commit)},
    {"edit_undo", FPTR(edit_undo)},
    {"edit_redo", FPTR(edit_redo)},
    {"edit_current", FPTR(edit_current)},
    {"edit_session_new", FPTR(edit_session_new)},
    {"edit_session_new_with_input", FPTR(edit_session_new_with_input)},
    {"edit_session_destroy", FPTR(edit_session_destroy)},
    {"edit_session_exec", FPTR(edit_session_exec)},
    {"edit_session_current", FPTR(edit_session_current)},
    {"edit_session_schema", FPTR(edit_session_schema)},
    {"edit_session_set_selection", FPTR(edit_session_set_selection)},
    {"edit_session_selection_anchor", FPTR(edit_session_selection_anchor)},
    {"edit_session_selection_head", FPTR(edit_session_selection_head)},
    {"edit_session_subscribe", FPTR(edit_session_subscribe)},

    // ========================================================================
    // TS runtime
    // ========================================================================
#ifndef LAMBDA_NO_JS
    {"ts_type_info", FPTR(ts_type_info)},
#endif // LAMBDA_NO_JS

#ifdef LAMBDA_RUBY
    // Ruby runtime functions
    {"rb_to_int", FPTR(rb_to_int)},
    {"rb_to_float", FPTR(rb_to_float)},
    {"rb_to_str", FPTR(rb_to_str)},
    {"rb_to_bool", FPTR(rb_to_bool)},
    {"rb_to_s", FPTR(rb_to_s)},
    {"rb_to_i", FPTR(rb_to_i)},
    {"rb_to_f", FPTR(rb_to_f)},
    {"rb_is_truthy", FPTR(rb_is_truthy)},
    {"rb_add", FPTR(rb_add)},
    {"rb_subtract", FPTR(rb_subtract)},
    {"rb_multiply", FPTR(rb_multiply)},
    {"rb_divide", FPTR(rb_divide)},
    {"rb_modulo", FPTR(rb_modulo)},
    {"rb_power", FPTR(rb_power)},
    {"rb_negate", FPTR(rb_negate)},
    {"rb_positive", FPTR(rb_positive)},
    {"rb_bit_not", FPTR(rb_bit_not)},
    {"rb_bit_and", FPTR(rb_bit_and)},
    {"rb_bit_or", FPTR(rb_bit_or)},
    {"rb_bit_xor", FPTR(rb_bit_xor)},
    {"rb_lshift", FPTR(rb_lshift)},
    {"rb_rshift", FPTR(rb_rshift)},
    {"rb_eq", FPTR(rb_eq)},
    {"rb_ne", FPTR(rb_ne)},
    {"rb_lt", FPTR(rb_lt)},
    {"rb_le", FPTR(rb_le)},
    {"rb_gt", FPTR(rb_gt)},
    {"rb_ge", FPTR(rb_ge)},
    {"rb_cmp", FPTR(rb_cmp)},
    {"rb_case_eq", FPTR(rb_case_eq)},
    {"rb_getattr", FPTR(rb_getattr)},
    {"rb_setattr", FPTR(rb_setattr)},
    {"rb_new_object", FPTR(rb_new_object)},
    {"rb_array_new", FPTR(rb_array_new)},
    {"rb_array_push", FPTR(rb_array_push)},
    {"rb_array_get", FPTR(rb_array_get)},
    {"rb_array_set", FPTR(rb_array_set)},
    {"rb_array_length", FPTR(rb_array_length)},
    {"rb_array_pop", FPTR(rb_array_pop)},
    {"rb_hash_new", FPTR(rb_hash_new)},
    {"rb_hash_get", FPTR(rb_hash_get)},
    {"rb_hash_set", FPTR(rb_hash_set)},
    {"rb_range_new", FPTR(rb_range_new)},
    {"rb_subscript_get", FPTR(rb_subscript_get)},
    {"rb_subscript_set", FPTR(rb_subscript_set)},
    {"rb_string_concat", FPTR(rb_string_concat)},
    {"rb_string_repeat", FPTR(rb_string_repeat)},
    {"rb_get_iterator", FPTR(rb_get_iterator)},
    {"rb_iterator_next", FPTR(rb_iterator_next)},
    {"rb_is_stop_iteration", FPTR(rb_is_stop_iteration)},
    {"rb_set_module_var", FPTR(rb_set_module_var)},
    {"rb_get_module_var", FPTR(rb_get_module_var)},
    {"rb_reset_module_vars", FPTR(rb_reset_module_vars)},
    {"rb_puts_one", FPTR(rb_puts_one)},
    {"rb_print_one", FPTR(rb_print_one)},
    {"rb_p_one", FPTR(rb_p_one)},
    {"rb_builtin_len", FPTR(rb_builtin_len)},
    {"rb_builtin_type", FPTR(rb_builtin_type)},
    {"rb_builtin_rand", FPTR(rb_builtin_rand)},
    {"rb_builtin_require_relative", FPTR(rb_builtin_require_relative)},
    // Phase 2: Class system
    {"rb_class_create", FPTR(rb_class_create)},
    {"rb_class_add_method", FPTR(rb_class_add_method)},
    {"rb_class_new_instance", FPTR(rb_class_new_instance)},
    {"rb_is_class", FPTR(rb_is_class)},
    {"rb_is_instance", FPTR(rb_is_instance)},
    {"rb_get_class", FPTR(rb_get_class)},
    {"rb_instance_getattr", FPTR(rb_instance_getattr)},
    {"rb_instance_setattr", FPTR(rb_instance_setattr)},
    {"rb_method_lookup", FPTR(rb_method_lookup)},
    {"rb_super_lookup", FPTR(rb_super_lookup)},
    {"rb_attr_reader", FPTR(rb_attr_reader)},
    {"rb_attr_writer", FPTR(rb_attr_writer)},
    {"rb_attr_accessor", FPTR(rb_attr_accessor)},
    // Phase 2: Block / Proc / Lambda
    {"rb_block_call", FPTR(rb_block_call)},
    {"rb_block_call_0", FPTR(rb_block_call_0)},
    {"rb_block_call_1", FPTR(rb_block_call_1)},
    {"rb_block_call_2", FPTR(rb_block_call_2)},
    // Phase 2: Iterator methods
    {"rb_array_each", FPTR(rb_array_each)},
    {"rb_array_map", FPTR(rb_array_map)},
    {"rb_array_select", FPTR(rb_array_select)},
    {"rb_array_reject", FPTR(rb_array_reject)},
    {"rb_array_reduce", FPTR(rb_array_reduce)},
    {"rb_array_each_with_index", FPTR(rb_array_each_with_index)},
    {"rb_array_any", FPTR(rb_array_any)},
    {"rb_array_all", FPTR(rb_array_all)},
    {"rb_array_find", FPTR(rb_array_find)},
    {"rb_int_times", FPTR(rb_int_times)},
    {"rb_int_upto", FPTR(rb_int_upto)},
    {"rb_int_downto", FPTR(rb_int_downto)},
    {"rb_array_flat_map", FPTR(rb_array_flat_map)},
    {"rb_array_each_with_object", FPTR(rb_array_each_with_object)},
    {"rb_array_sort_by", FPTR(rb_array_sort_by)},
    {"rb_array_min_by", FPTR(rb_array_min_by)},
    {"rb_array_max_by", FPTR(rb_array_max_by)},
    {"rb_array_reduce_no_init", FPTR(rb_array_reduce_no_init)},
    {"rb_hash_each", FPTR(rb_hash_each)},
    {"rb_hash_map", FPTR(rb_hash_map)},
    {"rb_hash_select", FPTR(rb_hash_select)},
    // Phase 3: Built-in method dispatchers
    {"rb_string_method", FPTR(rb_string_method)},
    {"rb_array_method", FPTR(rb_array_method)},
    {"rb_hash_method", FPTR(rb_hash_method)},
    {"rb_int_method", FPTR(rb_int_method)},
    {"rb_float_method", FPTR(rb_float_method)},
    // Phase 4: Exception handling
    {"rb_raise", FPTR(rb_raise)},
    {"rb_check_exception", FPTR(rb_check_exception)},
    {"rb_clear_exception", FPTR(rb_clear_exception)},
    {"rb_new_exception", FPTR(rb_new_exception)},
    {"rb_exception_get_type", FPTR(rb_exception_get_type)},
    {"rb_exception_get_message", FPTR(rb_exception_get_message)},
    // Phase 4: Dynamic dispatch / introspection
    {"rb_respond_to", FPTR(rb_respond_to)},
    {"rb_send", FPTR(rb_send)},
    // defined? keyword
    {"rb_defined", FPTR(rb_defined)},
    // File I/O
    {"rb_file_read", FPTR(rb_file_read)},
    {"rb_file_write", FPTR(rb_file_write)},
    {"rb_file_exist", FPTR(rb_file_exist)},
    // Regex
    {"rb_regex_new", FPTR(rb_regex_new)},
    {"rb_regex_match", FPTR(rb_regex_match)},
    {"rb_regex_test", FPTR(rb_regex_test)},
    {"rb_regex_scan", FPTR(rb_regex_scan)},
    {"rb_regex_gsub", FPTR(rb_regex_gsub)},
    {"rb_regex_sub", FPTR(rb_regex_sub)},
    {"rb_is_regex", FPTR(rb_is_regex)},
    {"rb_module_include", FPTR(rb_module_include)},
    // method_missing
    {"rb_call_method_missing", FPTR(rb_call_method_missing)},
    // Struct
    {"rb_struct_new", FPTR(rb_struct_new)},
    {"rb_struct_init", FPTR(rb_struct_init)},
    {"rb_is_struct", FPTR(rb_is_struct)},
    {"rb_struct_members", FPTR(rb_struct_members)},
#endif // LAMBDA_RUBY
};

const int jit_runtime_import_count = sizeof(jit_runtime_imports) / sizeof(jit_runtime_imports[0]);

#else
// IO static-values build (dylib): provide empty stubs
JitImport jit_runtime_imports[] = {{NULL, NULL}};
const int jit_runtime_import_count = 0;
#endif // !LAMBDA_IO_STATIC_VALUES

bool jit_import_validate_no_gc_allowlist(void) {
#ifdef LAMBDA_IO_STATIC_VALUES
    return true;
#else
    static const char* audited[] = {
        "memset", "memcpy", "fmod",
        "set_field_value", "lambda_set_field_f64", "map_shape_field_to_item",
        "lambda_stack_is_exhausted", "lambda_array_primitive_index",
#if defined(__APPLE__) || defined(__linux__)
        "sigsetjmp",
#else
        "setjmp",
#endif
        "is_truthy", "base_type",
        "push_d", "box_int64_value", "box_uint64_value",
        "int2it", "int2it_i64",
        "lambda_item_adopt_scalar_home", "lambda_item_resolve_pending",
        "owned_item_slot_store", "lambda_module_var_store", "lambda_module_var_at",
        "lambda_module_state_for_unit", "lambda_module_name_id_at",
        "lambda_active_module_name_id", "lambda_active_module_name_item",
        // full-contract interning uses heap-owned pool/hashmap metadata, without guest allocation
        // indexed string readers inspect the already-rooted Item without allocation.
        "fn_string_ord_at", "fn_string_char_word",
        "get_ascii_char_string",
        "fn_str_eq_ptr", "fn_string_freeze",
        "item_type_id", "it2l", "it2u", "it2d", "it2k", "it2i", "it2b", "it2s", "it2x",
        // these length readers use existing metadata; the element variant can allocate
        // while flattening spread attributes and remains MAY_GC.
        "fn_len_l", "fn_len_s",
        // v5 int lane: pure integer arithmetic on lane values, no allocation.
        "lambda_int_lane_to_double_c", "lambda_float_null_lane_c",
        "lambda_double_to_int_lane_c", "lambda_item_to_int_lane_c",
        "lambda_int_lane_add_slow", "lambda_int_lane_sub_slow", "lambda_int_lane_mul_slow",
        "lambda_int_lane_divmod_slow", "int2it_lane",
#ifndef LAMBDA_NO_JS
        "js_is_truthy", "js_is_nullish", "js_is_object_value",
        // Typed-array element kind is fixed by construction. This leaf only
        // reads the rooted receiver's immutable view descriptor; detached or
        // resized storage changes length/data, never the element kind.
        "js_typed_array_element_type",
        // D6.3.2: retired imports must leave this exact registry audit as well.
        "js_async_iterator_close_needs_await",
#endif // LAMBDA_NO_JS
        JIT_LIBM_LEAVES(JIT_LIBM_AUDIT_NAME)
        "fn_min2_u",
        "fn_max2_u",
        "fn_abs_f",
        "fabs",
        #ifndef LAMBDA_NO_JS
        "js_math_pow_d",
        "js_double_to_int32",
#ifdef LAMBDA_JS_EXEC_PROFILE
        // updates native counters; first-use getenv/atexit cannot collect or
        // re-enter JS. This diagnostic import is absent from release MIR.
        "js_opt_trace_record",
#endif
        "js_get_new_target",

#endif // LAMBDA_NO_JS
        "lambda_active_module_var_store",
        "lambda_active_module_var_at",
        // LR07-7 root-honesty probe. Reads one machine word, compares it
        // against the GC zone (`gc_is_managed`, a pure range query) and may
        // log; it allocates no GC object, never calls gc_collect, and never
        // re-enters generated code. The NO_GC claim is load-bearing rather
        // than cosmetic: as a MAY_GC row the emitter would publish every
        // probed register into a root slot at the probe's own call site,
        // rooting exactly the values the probe exists to catch as unrooted.
        // Emitted only under LAMBDA_ROOT_WITNESS, so release MIR has none.
        "lambda_jit_root_witness",
        // COW share-mark: one header bit, returns the argument (Tune29 §19.1)
        "cow_mark_shared", "cow_capture_value", "cow_bind_var",
        "cow_capture_value_profiled",
        // the constant-zero spine wrapper cannot reach fn_index or allocation.
        "cow_bind_rmw_root",
        "lambda_exec_profile_note_call",
    };
    const int audited_count = (int)(sizeof(audited) / sizeof(audited[0]));
    int no_gc_count = 0;
    for (int i = 0; i < jit_runtime_import_count; i++) {
        const JitImport* import = &jit_runtime_imports[i];
        if (import->metadata.gc_effect != JIT_EFFECT_NO_GC) continue;
        no_gc_count++;
        if (import->metadata.reentry_effect != JIT_REENTRY_NO ||
                import->metadata.ret_class == JIT_VALUE_UNKNOWN) return false;
        bool allowed = false;
        for (int ai = 0; ai < audited_count; ai++) {
            if (strcmp(import->name, audited[ai]) == 0) {
                allowed = true;
                break;
            }
        }
        // A new NO_GC entry must update this audited list; otherwise a table
        // edit could silently suppress required safepoint publication.
        if (!allowed) return false;
    }
    if (no_gc_count != audited_count) return false;
    for (int ai = 0; ai < audited_count; ai++) {
        bool found = false;
        for (int i = 0; i < jit_runtime_import_count; i++) {
            if (strcmp(jit_runtime_imports[i].name, audited[ai]) == 0 &&
                    jit_runtime_imports[i].metadata.gc_effect ==
                        JIT_EFFECT_NO_GC) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
#endif
}

#endif

// S17.8.1: the option names each system function defines. The AST builder
// rejects any other name in a literal options map at the call; a function
// reading an options value warns about one at run time. Functions not listed
// here are not yet migrated to the convention.
static const char* const io_grep_option_names[] = {
    "ignore_case", "word", "whole_line", "invert", "line", "byte_offset", "text", "line_ending",
    "context", "before", "after", "limit", "limit_per_file", "files", "count",
    "include", "exclude", "max_depth", "max_size", "hidden", "ignore", "binary",
    NULL,
};

// io.grep's options where they apply, and its own (FTX12)
static const char* const io_text_search_option_names[] = {
    "ignore_case", "word", "line", "byte_offset", "text", "line_ending",
    "context", "before", "after", "limit", "limit_per_file", "files", "count",
    "include", "exclude", "max_depth", "max_size", "hidden", "ignore", "binary",
    "unit", "rank", "language", "stopwords", "unaccent", "matches", "snippet",
    NULL,
};

static const char* const input_option_names[] = {
    "type", "flavor", "schema", "max_archive_bytes", "max_index_bytes", "max_member_bytes",
    "max_expanded_bytes", "max_entries", "max_name_bytes", "max_path_depth", "max_nesting_depth", NULL
};
static const char* const output_option_names[] = {
    "format", "mode", "atomic", "compression", "compression_level", "zip64", "deterministic",
    "max_archive_bytes", "max_index_bytes", "max_member_bytes", "max_expanded_bytes",
    "max_entries", "max_name_bytes", "max_path_depth", "max_nesting_depth", NULL
};
const char* const* sys_func_option_names(SysFunc fn, int* options_arg_index) {
    static const char* const exec_options[] = {"cwd", "env", "timeout_ms", "max_output_bytes",
        "progress", "progress_ms", NULL};
    static const char* const fetch_options[] = {"method", "body", "headers", "timeout", "user_agent",
        "follow_redirects", "verify_tls", "max_bytes", "to", "resume", "progress", "progress_ms", NULL};
    static const char* const disk_read_options[] = {"state", "token", "block_bytes", "max_bytes", "offset", "length", NULL};
    static const char* const hash_stream_options[] = {"state", "size", NULL};
    static const char* const disk_write_options[] = {"state", "expected", "size", "hash", NULL};
    static const char* const physics_options[] = {"steps", "sample_every", "bodies", "commands", "solver", "dynamics", "effort", "desired", "external", NULL};
    static const char* const mail_open_options[] = {"user", "password", "token", "pin", "timeout", "tls", NULL};
    static const char* const mail_command_options[] = {"to", NULL};
    static const char* const mail_send_options[] = {"user", "password", "token", "pin", "timeout", "tls",
        "from", "to", NULL};
    static const char* const websocket_options[] = {"timeout_ms", "max_message_bytes", "ca_file", "origin", "protocols", NULL};
    static const char* const websocket_listen_options[] = {"origins", "protocols", "max_message_bytes", "bind", NULL};
    static const char* const discovery_browse_options[] = {"names", "prefix", NULL};
    static const char* const rtc_options[] = {"stun", "bind", NULL};
    switch (fn) {
    case SYSPROC_IO_DISCOVERY_BROWSE:
        if (options_arg_index) *options_arg_index = 1;
        return discovery_browse_options;
    case SYSPROC_IO_RTC_CREATE:
        if (options_arg_index) *options_arg_index = 0;
        return rtc_options;
    case SYSPROC_IO_CRYPTO_HASH_STREAM:
        if (options_arg_index) *options_arg_index = 0;
        return hash_stream_options;
    case SYSPROC_IO_DISK_READ_STREAM:
        if (options_arg_index) *options_arg_index = 2;
        return disk_read_options;
    case SYSPROC_IO_DISK_WRITE_STREAM:
        if (options_arg_index) *options_arg_index = 2;
        return disk_write_options;
    case SYSPROC_IO_WEBSOCKET_LISTEN:
        if (options_arg_index) *options_arg_index = 1;
        return websocket_listen_options;
    case SYSPROC_IO_WEBSOCKET_OPEN:
        if (options_arg_index) *options_arg_index = 1;
        return websocket_options;
    case SYSPROC_IO_EXEC:
        if (options_arg_index) *options_arg_index = 2;
        return exec_options;
    case SYSPROC_FETCH:
    case SYSPROC_IO_FETCH:
        if (options_arg_index) *options_arg_index = 1;
        return fetch_options;
    case SYSFUNC_PHYSICS_SIMULATE:
        if (options_arg_index) *options_arg_index = 1;
        return physics_options;
    case SYSPROC_IO_MAIL_OPEN:
        if (options_arg_index) *options_arg_index = 1;
        return mail_open_options;
    case SYSPROC_IO_MAIL_COMMAND:
        if (options_arg_index) *options_arg_index = 3;
        return mail_command_options;
    case SYSPROC_IO_MAIL_SEND:
        if (options_arg_index) *options_arg_index = 1;
        return mail_send_options;
    case SYSFUNC_INPUT2:
        if (options_arg_index) *options_arg_index = 1;
        return input_option_names;
    case SYSPROC_OUTPUT3:
        if (options_arg_index) *options_arg_index = 2;
        return output_option_names;
    case SYSPROC_IO_GREP:
        if (options_arg_index) *options_arg_index = 2;
        return io_grep_option_names;
    case SYSPROC_IO_TEXT_SEARCH:
        if (options_arg_index) *options_arg_index = 2;
        return io_text_search_option_names;
    default:
        return NULL;
    }
}

bool sys_func_option_known(SysFunc fn, const char* name, size_t length) {
    const char* const* names = sys_func_option_names(fn, NULL);
    if (!names) return true;
    for (int i = 0; names[i]; i++) {
        if (strlen(names[i]) == length && memcmp(names[i], name, length) == 0) return true;
    }
    return false;
}

#pragma clang diagnostic pop // -Wcast-function-type-mismatch (FPTR/NPTR registry erasure)
