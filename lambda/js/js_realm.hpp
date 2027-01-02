#pragma once
#include "../lambda-data.hpp"

// D8.4.1, D8.4.5. The interpreter and hosts see the owning realm and
// its operations without depending on compiler plans or program layout.
struct MvpLmdProgram;
struct MvpLmdLibraryState;
struct JsPropertyDescriptor;
struct JsScript;
struct Runtime;

enum MvpLmdInternalName {
    LMD_INTERNAL_PROTOTYPE, LMD_INTERNAL_EXTENSIBLE, LMD_INTERNAL_PRIMITIVE,
    LMD_INTERNAL_DATE, LMD_INTERNAL_ERROR, LMD_INTERNAL_ARGUMENTS,
    LMD_INTERNAL_REGEXP_SOURCE, LMD_INTERNAL_REGEXP_FLAGS,
    LMD_INTERNAL_REGEXP_ITERATOR, LMD_INTERNAL_REGEXP_ITERATOR_STRING,
    LMD_INTERNAL_REGEXP_ITERATOR_GLOBAL, LMD_INTERNAL_REGEXP_ITERATOR_UNICODE,
    LMD_INTERNAL_REGEXP_ITERATOR_DONE, LMD_INTERNAL_ITERATOR_NEXT,
    LMD_INTERNAL_CUSTOM_ELEMENT_NAME, LMD_INTERNAL_URL,
    LMD_INTERNAL_PERFORMANCE_OBSERVER, LMD_INTERNAL_PERFORMANCE_ENTRY_LIST,
    LMD_INTERNAL_READABLE_STREAM,
    LMD_INTERNAL_DOCUMENT_LOCATION, LMD_INTERNAL_LOCATION_DOCUMENT,
    LMD_INTERNAL_NAME_COUNT
};
NameRef mvp_lmd_internal_name(MvpLmdInternalName name);

class MvpLmdRealmScope {
    MvpLmdLibraryState* previous;
    MvpLmdLibraryState* foreign;
    MvpLmdLibraryState* current;
    void* previous_promise_context = NULL;
public:
    explicit MvpLmdRealmScope(MvpLmdProgram* program, bool native_realm = false);
    ~MvpLmdRealmScope();
    Item complete(Item result, bool force_error_payload = false);
};

enum MvpLmdProperty { LMD_PROP_GET, LMD_PROP_CALLEE, LMD_PROP_SET, LMD_PROP_DELETE,
    LMD_PROP_OWN, LMD_PROP_HAS, LMD_PROP_KEYS, LMD_PROP_VALUES, LMD_PROP_ENTRIES,
    LMD_PROP_INITIALIZE, LMD_PROP_CREATE_DATA, LMD_PROP_PRESENT,
    LMD_PROP_GET_BINDING, // GetBindingValue: absent properties raise ReferenceError.
    LMD_PROP_STRICT = 256,
    // operation-local proof: no indexed descriptors or inherited indices; writable length/extensible for edits.
    LMD_PROP_OWN_STORAGE = 512, LMD_PROP_NON_ENUMERABLE = 1024 };

Item mvp_lmd_realm_intrinsic(const char* name, size_t length);
const char* mvp_lmd_program_reference(MvpLmdProgram* program);
Item mvp_lmd_typed_array_store(Item owner, double index, Item value);
extern "C" Item mvp_lmd_array_index_property(Item owner, int64_t index, Item value, int64_t operation);
extern "C" Item mvp_lmd_set_prototype(Item object, Item prototype);
extern "C" Item mvp_lmd_property_delete(Item owner, Item name);
MvpLmdProgram* mvp_lmd_active_program();
Item mvp_lmd_realm_caught_error(Item carrier);

// A companion shape marks host arrays with native descriptor semantics.
static inline bool js_array_has_host_properties(const Array* array) {
    Map* properties = js_array_props(array);
    TypeMap* shape = properties ? (TypeMap*)properties->type : NULL;
    return shape && shape->js_meta && !shape->nominal;
}

struct JsInterpHostOps;
const JsInterpHostOps* mvp_lmd_interpreter_ops(Runtime*);
// Guard the exact cached next and fresh pair protocol before touching the cursor.
extern "C" int64_t mvp_lmd_take_iterator_pair(Item record, Item* first, Item* second);
#ifndef NDEBUG
struct JsPairCounts { uint64_t direct, materialized, cloned; };
extern thread_local JsPairCounts js_pair_counts;
#endif
MvpLmdProgram* mvp_lmd_interpreter_program(const JsInterpHostOps*);
Item mvp_lmd_dynamic_import_value(MvpLmdProgram*, Item, bool module_export = false);
Item mvp_lmd_dynamic_unwrap_function(Item);
// publish a native host family's lazy descriptor into the canonical global.
Item mvp_lmd_import_host_property(MvpLmdProgram*, Item owner, Item key,
    const JsPropertyDescriptor*);
Item mvp_lmd_dynamic_global_this(MvpLmdProgram*, bool required = true);

// D8.4.5: the interpreter rechecks each selected carrier on every loop entry.
struct JsLoopInputKinds {
    uint32_t arrays;
    uint32_t views;
};

struct MvpLmdSelection {
    JsScript* script;
    uint32_t function_id;
    uint32_t tail_start = 0; // zero selects the entire definition
    uint32_t functions = 0;
    uint32_t references = 0;
    bool numeric_recursion = false;
    JsLoopInputKinds loop_inputs = {};
};
StrBuf* mvp_lmd_select_satellite(MvpLmdSelection*);
Item mvp_lmd_compile_satellite(Runtime*, const MvpLmdSelection&, StrBuf* source);
Item mvp_lmd_compile_function_satellite(Runtime*, JsScript*, uint32_t function_id, bool numeric_recursion);
Item mvp_lmd_call_function_satellite(Item compiled, Item source, Item receiver,
    Item* arguments, int count, uint64_t* result_home);
void mvp_lmd_runtime_reset();
// Runtime-only realm setup, shared by native AST and cached MIR entry.
Item mvp_lmd_ensure_runtime_realm(Runtime* runtime);
Item mvp_lmd_create_interpreter_realm();
