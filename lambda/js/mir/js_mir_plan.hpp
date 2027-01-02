#pragma once

#include "js_mir_internal.h"

// D8.2.4. Planning and lowering share facts local to one compiler unit.
// Numeric presence and JS coercion rules stay out of the common emitter.
struct LmdValue { MIR_reg_t reg; unsigned kind; bool literal = false; double number = 0; bool integer = false; LmdRange range;
    MIR_reg_t number_present = 0; };
struct LmdScalarField { LmdValue value; unsigned kinds; bool written; bool integer;
    LmdRange range; int home; AstNode* initializer; };
struct LmdInlineFrame { LmdInlineFrame* parent; LmdFunction* function; int count;
    LmdBinding* bindings[32]; LmdScalarField slots[32];
    LmdObjectPlan* plans[32]; bool guarded[32]; MIR_reg_t receiver;
    MIR_label_t exit; MIR_reg_t result; LmdObjectPlan* scalar_receiver;
    MIR_reg_t self; MIR_reg_t receiver_cell;
    LmdNumericRegion* region; LmdValue region_values[16]; LmdObjectPlan* scalar_return;
    unsigned result_kind;
    LmdBinding* callback_binding; LmdFunction* callback;
    const LmdInlineBody* callback_body; MIR_reg_t callback_receiver_cell; };

namespace js_mir_plan {
struct MathOperation { const char* name; const char* native; int arity;
    double (*unary)(double); double (*binary)(double, double); bool binary_once = false; };
inline const MathOperation math_operations[] = {
    {"sqrt", "sqrt", 1, sqrt}, {"sin", "sin", 1, sin}, {"floor", "floor", 1, floor}, {"trunc", "trunc", 1, trunc},
    {"abs", "fn_abs_f", 1, fn_abs_f}, {"min", "fn_min2_u", 2, NULL, fn_min2_u}, {"max", "fn_max2_u", 2, NULL, fn_max2_u},
    {"ceil", "ceil", 1, ceil}, {"cos", "cos", 1, cos}, {"round", "floor", 1, floor}, {"random", "math_splitmix64", 0},
    {"pow", "mvp_lmd_number_pow", 2, NULL, mvp_lmd_number_pow, true}};
struct LmdTypes { MvpLmdProgram* p; bool changed; LmdFunction* owner = NULL; LmdInlineFrame* facts = NULL; };
struct LmdShapes { MvpLmdProgram* program; LmdFunction* owner; bool changed; };
static inline bool is_boxed(LmdValue v) { return v.kind & K_BOXED; }
static inline unsigned semantic(LmdValue v) { return v.kind & K_ANY; }
static inline bool finite_integer(double value) {
    return isfinite(value) && value >= INT53_MIN && value <= INT53_MAX &&
        value == trunc(value) && !(value == 0 && signbit(value));
}
LmdBinding* binding(MvpLmdProgram* p, NameEntry* entry);
LmdBinding* identifier_binding(MvpLmdProgram* p, AstIdentNode* id);
LmdRegionRead* numeric_region_read(MvpLmdProgram* p, LmdNumericRegion* region, AstNode* site);
LmdFunction* function(MvpLmdProgram* p, AstNode* ast);
bool named(String* s, const char* name);
String* property_spelling(AstNode* key, bool computed);
String* member_spelling(AstFieldNode* member);
int math_operation_id(String* key);
int math_operation(MvpLmdProgram* p, AstCallNode* call);
MvpLmdClass* class_plan(MvpLmdProgram* p, AstClassNode* ast, LmdBinding* name = NULL);
LmdBinding* private_binding(MvpLmdProgram* p, AstNode* site, String* name,
        LmdFunction* declaring_function = NULL);
bool program_has_existing_global(MvpLmdProgram* p);
String* global_self_alias_store(MvpLmdProgram* p, AstNode* node);
bool pattern_iterators_are_intrinsic(MvpLmdProgram* p);
bool eval_reference_site(MvpLmdProgram* p, AstNode* node);
LmdFunction* direct_target(MvpLmdProgram* p, AstCallNode* call);
int predicted_method_classes(MvpLmdProgram* p, AstNode* receiver,
        String* name, MvpLmdClass** classes, ShapeEntry** fields);
unsigned binary_kind(Operator op, unsigned left, unsigned right, bool bigints = false);
bool numeric_operands(Operator op, unsigned left, unsigned right, bool inert = false);
unsigned kind(MvpLmdProgram* p, AstNode* n, LmdInlineFrame* facts = NULL);
LmdArrayFacts array_facts(MvpLmdProgram* p, AstNode* n);
bool falls_through(AstNode* n);
void type_walk(AstNode* n, void* arg);
LmdRange finite_range(double lower, double upper);
LmdRange range_binary(Operator operation, LmdRange left, LmdRange right);
LmdRange range(MvpLmdProgram* p, AstNode* n, bool scoped = false, bool present_only = false);
AstNode* enclosing_loop(MvpLmdProgram* p, AstNode* node, LmdFunction* owner, bool include_for_of = false);
bool integer_binding_writes(MvpLmdProgram* p, LmdBinding* binding, bool positive_only, double* lower);
LmdRange ordered_integer_range(MvpLmdProgram* p, LmdBinding* binding, AstBinaryNode* condition);
void plan_library_shapes(MvpLmdProgram* p, bool metadata_only = false);
void reset_representation_facts(MvpLmdProgram* p);
int representation_pass(void* opaque);
void plan_objects(AstNode* node, void* opaque);
void shape_walk(AstNode* node, void* opaque);
void plan_deleted_shapes(MvpLmdProgram* p);
LmdObjectPlan* scalar_constructor_plan(MvpLmdProgram* p, AstNode* node,
    const LmdValue* native_values = NULL);
void plan_scalar_objects(MvpLmdProgram* p);
bool dense_append_loop(MvpLmdProgram* p, AstFieldNode* field, AstNode* write);
bool unit_excludes_sparse_arrays(MvpLmdProgram* p, LmdBinding* local = NULL);
bool constructor_layout_reusable(MvpLmdProgram*, AstNode*, bool value = false,
    bool construction = false, int depth = 0);
bool global_bindings_are_exposed(MvpLmdProgram* p);
bool primitive_property_key(MvpLmdProgram* p, AstNode* node, AstNode** path, int depth = 0,
    unsigned primitive = K_NUMBER | K_BOOL | K_NULL | K_UNDEFINED | K_BIGINT, uint8_t* visited = NULL);
bool computed_read_is_observation(MvpLmdProgram* p, AstFieldNode* member);
bool fixed_prototype_setup(MvpLmdProgram* p);
void plan_fixed_global_bindings(MvpLmdProgram* p);
bool shape_union(LmdShapeSet* target, LmdShapeSet incoming);
LmdShapeSet object_shapes(MvpLmdProgram* p, AstNode* node, int depth = 0);
LmdObjectPlan* object_plan(MvpLmdProgram* p, AstNode* node, bool constructor = false);
LmdScalarFactoryPlan* scalar_factory_plan(LmdObjectPlan* plan);
Operator compound_operator(Operator op);
int admission_pass(void* opaque);
} // namespace js_mir_plan
