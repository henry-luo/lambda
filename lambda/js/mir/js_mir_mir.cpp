#include "js_mir_plan.hpp"
#include "../js_execution.hpp"

using namespace js_mir_plan;

// MIR needs ABI offsets for inherited callable and nominal class records, as in the Lambda emitter.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
static constexpr size_t LMD_CALLABLE_HOME_OFFSET = offsetof(MvpLmdCallable, home);
static constexpr size_t LMD_CLASS_VALUES_OFFSET = offsetof(MvpLmdClass, values);
static constexpr size_t LMD_CLASS_FIELD_KEYS_OFFSET = offsetof(MvpLmdClass, field_keys);
static constexpr size_t LMD_CLASS_INITIALIZERS_OFFSET = offsetof(MvpLmdClass, initializers);
#pragma clang diagnostic pop
static const ArrayNumElemType typed_lanes[] = {ELEM_INT32, ELEM_UINT8, ELEM_FLOAT64};
void mvp_lmd_code_retain(MvpLmdCode* code) {
    if (code) atomic_inc32(&code->references);
}
void mvp_lmd_code_release(MvpLmdCode* code) {
    if (!code || atomic_dec32(&code->references)) return;
    if (code->mir) { MIR_gen_finish(code->mir); MIR_finish(code->mir); }
    strbuf_free(code->image); arraylist_free(code->addresses);
    mem_free(code->source); mem_free(code->reference); mem_free(code);
}
size_t mvp_lmd_code_bytes(const MvpLmdCode* code) {
    return code ? sizeof(*code) + code->image->length +
        code->addresses->length * sizeof(void*) + code->source_length +
        (code->reference ? strlen(code->reference) + 1 : 0) : 0;
}
struct LmdControl {
    LmdControl* parent;
    MIR_label_t stop;
    MIR_label_t next;
    const char* label;
    int label_len;
    AstNode* loop_target;
    MIR_reg_t iteration_owner = 0;
    MIR_reg_t iteration_active = 0;
    MIR_reg_t iterator_record = 0;
    bool async_iterator = false;
    MIR_label_t error_label = NULL;
    MIR_reg_t error = 0;
};
struct LmdCompletion {
    LmdCompletion* parent;
    LmdControl* control;
    AstNode* finalizer;
    MIR_label_t handler;
    MIR_reg_t error;
    MIR_reg_t eval_env = 0;
    NameScope* eval_scope = NULL;
};
struct LmdNumberFacts {
    LmdNumberFacts* parent;
    LmdBinding* bindings[2];
    LmdRange ranges[2];
};
struct LmdCompiler {
    MvpLmdProgram* program;
    LmdFunction* function;
    MirEmitter em;
    MIR_reg_t unit;
    MIR_reg_t caller_file;
    size_t caller_file_offset;
    MIR_reg_t arguments;
    MIR_reg_t argc;
    MIR_reg_t self;
    MIR_reg_t argument_span;
    MIR_insn_t argument_fixup;
    int argument_count;
    unsigned allocating_inline_nodes;
    unsigned method_inline_nodes;
    MIR_label_t optional_exit;
    LmdControl* control;
    LmdCompletion* completion;
    LmdNumberFacts* number_facts;
    bool strict;
    LmdInlineFrame* inlining;
    MIR_label_t integer_bail;
    MIR_reg_t receiver;
    MIR_reg_t new_target;
    MIR_reg_t receiver_cell;
    MvpLmdClass* initializer_class;
    LmdBinding* dense_arrays[8];
    int dense_array_count;
    LmdDenseArrayLoopPlan* dense_loop;
    MIR_reg_t eval_env;
    NameScope* eval_scope;
    bool parameter_initializer;
    int compact_generator_kind;
};
struct LmdDenseArrayLoopPlan {
    LmdCompiler* compiler; AstLoopControlNode* node; LmdBinding* arrays[8];
    int count; int reads; int nodes; bool allowed; MIR_label_t bail;
    int element_writes; bool nested;
    int writes; LmdBinding* written[32]; LmdValue snapshots[32];
};
struct LmdReference { LmdBinding* binding; LmdValue owner; MIR_reg_t key;
    bool key_known = false; int64_t index = 0; MIR_reg_t name = 0; LmdObjectPlan* plan = NULL; ShapeEntry* field = NULL; int method = 0; LmdShapeSet shapes = {}; String* spelling = NULL; bool guarded = false;
    unsigned lanes = 0; bool numeric_key = false; bool in_bounds = false; LmdRange elements;
    MIR_reg_t key_present = 0; String* string_literal = NULL; LmdValue deferred_name = {}; MIR_reg_t receiver = 0;
    bool dense_storage = false; bool uncoerced_name = false; MIR_reg_t with_object = 0;
    bool invalid_target = false; bool private_element = false;
    MIR_reg_t eval_reference = 0; MIR_reg_t global_presence = 0; };
enum { MVP_LMD_COMPACT_REGISTER_BUDGET = 4096, MVP_LMD_INLINE_ALLOCATION_NODE_BUDGET = 48 };
struct LmdPrivateNameInit { NameRef spelling; uint32_t slot; };

static MIR_op_t reg(LmdCompiler* c, MIR_reg_t r) { return MIR_new_reg_op(c->em.ctx, r); }
static MIR_op_t integer(LmdCompiler* c, uint64_t v) { return MIR_new_uint_op(c->em.ctx, v); }
static MIR_label_t label(LmdCompiler* c) { return em_new_label(&c->em); }
static void put_label(LmdCompiler* c, MIR_label_t l) { em_emit_label(&c->em, l); }
static void jump(LmdCompiler* c, MIR_label_t l) {
    em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_JMP, MIR_new_label_op(c->em.ctx, l)));
}
static void move(LmdCompiler* c, MIR_reg_t dst, MIR_op_t value, bool number = false) {
    em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, number ? MIR_DMOV : MIR_MOV, reg(c, dst), value));
}
static MIR_reg_t constant(LmdCompiler* c, uint64_t value) {
    MIR_reg_t r = em_new_reg(&c->em, "constant", MIR_T_I64); move(c, r, integer(c, value)); return r;
}
static MIR_reg_t relocated_constant(LmdCompiler* c, uint64_t value) {
    if (!c->program->relocatable) return constant(c, value);
    ArrayList* sites = c->program->relocations;
    int index = sites->length;
    // one slot per emitted operand keeps the layout independent of pointer
    // identity, interning, and allocator reuse in another realm (D8.5.1).
    if (!arraylist_append(sites, (void*)value)) {
        mvp_lmd_program_diagnostic(c->program, NULL, "relocation allocation failed"); return constant(c, 0);
    }
    MIR_reg_t table = em_load_at(&c->em, c->unit, offsetof(MvpLmdProgram, relocations), MIR_T_I64, "relocations");
    MIR_reg_t data = em_load_at(&c->em, table, offsetof(ArrayList, data), MIR_T_I64, "relocation_data");
    return em_load_at(&c->em, data, index * sizeof(void*), MIR_T_I64, "relocated_constant");
}
static MIR_op_t relocated(LmdCompiler* c, uint64_t value) {
    return c->program->relocatable ? reg(c, relocated_constant(c, value)) : integer(c, value);
}
static bool passive_array_literal(AstNode* node, uint64_t* nodes, bool* composite) {
    (*nodes)++;
    if (node->node_type == AST_NODE_ARRAY) {
        for (AstNode* child = ((AstArrayNode*)node)->item; child; child = child->next) {
            if (child->node_type == AST_NODE_ARRAY) *composite = true;
            if (!passive_array_literal(child, nodes, composite)) return false;
        }
        return true;
    }
    if (node->node_type == AST_NODE_NULL) return true;
    if (node->node_type != AST_NODE_LITERAL) return false;
    auto* literal = (AstLiteralNode*)node;
    return !literal->is_bigint && literal->literal_type >= AST_LITERAL_NUMBER &&
        literal->literal_type <= AST_LITERAL_UNDEFINED;
}
static uint64_t passive_literal_item(AstNode* node) {
    if (node->node_type == AST_NODE_NULL) return ITEM_JS_DELETED_SENTINEL;
    auto* literal = (AstLiteralNode*)node;
    switch (literal->literal_type) {
    case AST_LITERAL_NUMBER:
        return finite_integer(literal->value.number_value)
            ? i2it((int64_t)literal->value.number_value)
            : lambda_float_ptr_to_item(&literal->value.number_value).item;
    case AST_LITERAL_STRING: return s2it(literal->value.string_value);
    case AST_LITERAL_BOOLEAN: return b2it(literal->value.boolean_value);
    case AST_LITERAL_NULL: return ITEM_NULL;
    default: return ITEM_JS_UNDEFINED;
    }
}
static bool build_array_recipe(MvpLmdProgram* program, AstNode* node, JsStaticLiteralRecipe* recipe) {
    if (node->node_type == AST_NODE_ARRAY) {
        auto* array = (AstArrayNode*)node;
        recipe->kind = JS_STATIC_LITERAL_ARRAY;
        recipe->length = array->length;
        auto* children = array->length ? (JsStaticLiteralRecipe*)pool_calloc(program->frontend->pool,
            (size_t)array->length * sizeof(JsStaticLiteralRecipe)) : NULL;
        if (array->length && !children) return false;
        recipe->children = children;
        int index = 0;
        for (AstNode* child = array->item; child; child = child->next, index++)
            if (!build_array_recipe(program, child, &children[index])) return false;
        return true;
    }
    recipe->immediate = passive_literal_item(node);
    return true;
}
static LmdValue number(LmdCompiler* c, double value) {
    bool integral = finite_integer(value);
    // inlined arithmetic retains its callee's numeric region, independently of the caller.
    LmdFunction* owner = c->inlining ? c->inlining->function : c->function;
    bool native_int = integral && (c->integer_bail || !owner->native || owner->integer_region);
    MIR_reg_t r = em_new_reg(&c->em, "number", native_int ? MIR_T_I64 : MIR_T_D);
    move(c, r, native_int ? MIR_new_int_op(c->em.ctx, (int64_t)value) :
        MIR_new_double_op(c->em.ctx, value), !native_int);
    return {r, K_NUMBER, true, value, native_int, integral ? finite_range(value, value) : LmdRange{0, 0, 2}};
}
static MIR_reg_t op(LmdCompiler* c, MIR_insn_code_t code, MIR_op_t a, MIR_op_t b,
        MIR_type_t type = MIR_T_I64) {
    MIR_reg_t r = em_new_reg(&c->em, "value", type);
    em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, code, reg(c, r), a, b)); return r;
}
static void branch(LmdCompiler* c, MIR_insn_code_t code, MIR_label_t l,
        MIR_op_t a, MIR_op_t b) {
    em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, code, MIR_new_label_op(c->em.ctx, l), a, b));
}
static void branch_truth(LmdCompiler* c, MIR_label_t l, MIR_reg_t r, bool yes = true) {
    em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, yes ? MIR_BT : MIR_BF,
        MIR_new_label_op(c->em.ctx, l), reg(c, r)));
}
static void root_value(void* owner, MIR_reg_t r, JitValueClass cls) {
    LmdCompiler* c = (LmdCompiler*)owner;
    MirFrameState* f = &c->em.frame;
    if (!em_root_note_candidate(&f->gc_candidates, &f->gc_candidate_count,
            &f->gc_candidate_capacity, &f->gc_candidate_by_reg,
            &f->gc_candidate_by_reg_capacity, r, cls, 0)) abort();
}
static LmdValue boxed(LmdCompiler* c, MIR_reg_t r, unsigned hint = K_ANY) {
    root_value(c, r, JIT_VALUE_BOXED_ITEM); return {r, hint | K_BOXED};
}
static LmdValue expression(LmdCompiler* c, AstNode* n, bool borrow_scalar = false, bool numeric = false, bool chain_continuation = false);
static LmdValue box(LmdCompiler* c, LmdValue value);
static MIR_reg_t to_number(LmdCompiler* c, LmdValue value);
static MIR_reg_t truth(LmdCompiler* c, LmdValue value);
static MIR_reg_t tag(LmdCompiler* c, LmdValue value);
static MIR_reg_t guard_property_nominal(LmdCompiler* c, MIR_reg_t shape, MIR_label_t miss,
        bool allow_plain = false) {
    TypeMap marker = {};
    MIR_reg_t nominal = em_load_at(&c->em, shape,
        (char*)&marker.nominal - (char*)&marker, MIR_T_I64, "own_nominal");
    branch(c, MIR_BEQ, miss, reg(c, nominal), integer(c, 0));
    MIR_reg_t extension = em_load_at(&c->em, nominal,
        offsetof(TypeNominal, extension), MIR_T_I64, "own_extension");
    MIR_label_t owned = allow_plain ? label(c) : NULL;
    if (owned) branch(c, MIR_BEQ, owned, reg(c, extension),
        relocated(c, (uint64_t)&mvp_lmd_plain_extension));
    branch(c, MIR_BNE, miss, reg(c, extension), relocated(c, (uint64_t)&mvp_lmd_class_extension));
    if (owned) put_label(c, owned);
    return nominal;
}
// ordinary function instances share the same carrier and nominal proof in both read paths.
static MIR_reg_t guard_function_instance(LmdCompiler* c, MIR_reg_t owner, MIR_label_t miss,
        MIR_reg_t* constructor = NULL) {
    em_guard_container(&c->em, owner, LMD_TYPE_MAP, miss);
    branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, owner,
        LAMBDA_GC_OFF_CONTAINER_MAP_KIND, MIR_T_U8, "own_map_kind")), integer(c, MAP_KIND_PLAIN));
    MIR_reg_t shape = em_load_at(&c->em, owner, LAMBDA_GC_OFF_MAP_TYPE, MIR_T_I64, "own_shape");
    branch(c, MIR_BEQ, miss, reg(c, shape), integer(c, 0));
    TypeMap marker = {};
    branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, shape,
        (char*)&marker.js_meta - (char*)&marker, MIR_T_I64, "own_js_meta")), integer(c, 0));
    MIR_reg_t nominal = guard_property_nominal(c, shape, miss);
    MIR_reg_t cls = em_load_at(&c->em, nominal,
        offsetof(TypeNominal, extension_data), MIR_T_I64, "own_class");
    branch(c, MIR_BEQ, miss, reg(c, cls), integer(c, 0));
    MvpLmdClass class_marker = {};
    MIR_reg_t function = em_load_at(&c->em, cls,
        (char*)&class_marker.owner - (char*)&class_marker, MIR_T_I64, "own_constructor");
    branch(c, MIR_BEQ, miss, reg(c, function), integer(c, 0));
    if (constructor) *constructor = function;
    return shape;
}
static MIR_reg_t property_access(LmdCompiler* c, int operation, MIR_reg_t owner,
    MIR_reg_t name = 0, MIR_reg_t value = 0, String* spelling = NULL, bool numeric = false,
    const LmdValue* native_value = NULL, bool plain = false, unsigned owner_kind = K_ANY,
    bool computed_own = false);
static void branch_condition(LmdCompiler* c, AstNode* node, MIR_label_t target, bool yes = true);
static void statement(LmdCompiler* c, AstNode* n);
static LmdValue class_expression(LmdCompiler* c, AstClassNode* ast, MIR_reg_t inferred_name = 0);
static MIR_reg_t scalar_reg(LmdCompiler* c, LmdValue value, unsigned kind, bool integral = false) {
    if (integral) {
        bool optional = kind == (K_NUMBER | K_UNDEFINED);
        if (value.integer && (optional || !value.number_present)) return value.reg;
        MIR_reg_t result = em_new_reg(&c->em, "proven_integer", MIR_T_I64);
        MIR_label_t absent = optional ? label(c) : NULL;
        if (optional) {
            move(c, result, integer(c, 0));
            if (value.number_present) branch_truth(c, absent, value.number_present, false);
            else branch(c, MIR_BEQ, absent, reg(c, tag(c, value)), integer(c, LMD_TYPE_UNDEFINED));
            value.number_present = 0; value.kind = K_NUMBER | (value.kind & K_BOXED);
        }
        em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_D2I, reg(c, result), reg(c, to_number(c, value))));
        if (absent) put_label(c, absent);
        return result;
    }
    return (kind & K_NUMBER) ? to_number(c, value) : truth(c, value);
}
static bool materialize_integer_operand(LmdCompiler* c, LmdValue* value) {
    // a finite integer proof belongs at the consumer, without changing the binding's arithmetic lane.
    if (!value->integer && !is_boxed(*value) && !value->number_present &&
            semantic(*value) == K_NUMBER && value->range.state == 1) {
        value->reg = scalar_reg(c, *value, K_NUMBER, true);
        value->integer = true;
    }
    return value->integer && !value->number_present;
}
static void check_error(LmdCompiler* c, MIR_reg_t result);
static MIR_reg_t emit_await(LmdCompiler* c, MIR_reg_t value) {
    MIR_reg_t resumed;
    if (c->function->ast && c->function->ast->is_generator)
        resumed = em_call_2(&c->em, "js_gen_park", MIR_T_I64, MIR_T_I64, reg(c, value),
            MIR_T_I64, integer(c, JS_GEN_PARK_AWAIT), true);
    else resumed = em_call_1(&c->em, "js_await_park", MIR_T_I64, MIR_T_I64, reg(c, value), true);
    // a shared Promise may have been fulfilled by a native Lambda procedure.
    return em_call_3(&c->em, "mvp_lmd_dynamic_import_value", MIR_T_I64,
        MIR_T_P, reg(c, c->unit), MIR_T_I64, reg(c, resumed), MIR_T_I64, integer(c, 0), true);
}
static void release_iterators(LmdCompiler* c, LmdControl* through = NULL, MIR_reg_t error = 0) {
    for (LmdControl* control = c->control; control && control != through; control = control->parent) {
        if (!control->iteration_active) continue;
        MIR_label_t done = label(c);
        branch_truth(c, done, control->iteration_active, false);
        move(c, control->iteration_active, integer(c, 0));
        if (control->iterator_record) {
            // the pending completion must survive user code invoked by IteratorClose.
            if (error) boxed(c, error);
            MIR_label_t native = label(c);
            branch(c, MIR_BEQ, native, reg(c, control->iterator_record), integer(c, ITEM_NULL));
            MIR_reg_t closed = control->async_iterator
                ? em_call_3(&c->em, "mvp_lmd_iterator_close_mode", MIR_T_I64,
                    MIR_T_I64, reg(c, control->iterator_record), MIR_T_I64,
                    error ? reg(c, error) : integer(c, ITEM_JS_UNDEFINED), MIR_T_I64, integer(c, 1), true)
                : em_call_2(&c->em, "mvp_lmd_iterator_close", MIR_T_I64,
                    MIR_T_I64, reg(c, control->iterator_record), MIR_T_I64,
                    error ? reg(c, error) : integer(c, ITEM_JS_UNDEFINED), true);
            if (!error) {
                // Close belongs outside the exited loop, including its body-local catches.
                LmdControl* saved_control = c->control; LmdCompletion* saved_completion = c->completion;
                c->control = control->parent;
                while (c->completion) {
                    bool inside = false;
                    for (LmdControl* owner = c->completion->control; owner; owner = owner->parent)
                        if (owner == control) { inside = true; break; }
                    if (!inside) break;
                    c->completion = c->completion->parent;
                }
                check_error(c, closed); c->control = saved_control; c->completion = saved_completion;
            }
            jump(c, done); put_label(c, native);
        }
        MIR_reg_t count = em_load_at(&c->em, control->iteration_owner,
            offsetof(LambdaGcOrderedMapLayout, cursors), MIR_T_I64, "active_cursors");
        em_store_at(&c->em, control->iteration_owner, offsetof(LambdaGcOrderedMapLayout, cursors), MIR_T_I64,
            op(c, MIR_SUB, reg(c, count), integer(c, 1)));
        move(c, control->iteration_active, integer(c, 0)); put_label(c, done);
    }
}
static void return_error(LmdCompiler* c, MIR_reg_t error) {
    // errors crossing the same lexical iterator share one cold close block.
    LmdControl* through = c->completion ? c->completion->control : NULL;
    for (LmdControl* control = c->control; control && control != through; control = control->parent) {
        if (!control->iteration_active) continue;
        if (!control->error_label) {
            control->error_label = label(c);
            control->error = em_new_reg(&c->em, "iterator_error", MIR_T_I64);
            boxed(c, control->error);
        }
        move(c, control->error, reg(c, error));
        jump(c, control->error_label); return;
    }
    if (c->completion) {
        release_iterators(c, c->completion->control, error);
        move(c, c->completion->error, reg(c, error));
        jump(c, c->completion->handler); return;
    }
    release_iterators(c, NULL, error);
    MIR_op_t placeholder = c->em.frame.return_type == MIR_T_D
        ? MIR_new_double_op(c->em.ctx, 0) : integer(c, 0);
    em_stage_function_return(&c->em, c->function->native ? placeholder : reg(c, error), error);
}
static void emit_iterator_error_pad(LmdCompiler* c, LmdControl* control) {
    if (!control->error_label) return;
    LmdControl* saved = c->control;
    put_label(c, control->error_label);
    c->control = control;
    release_iterators(c, control->parent, control->error);
    // outer handlers retain their lexical iterator boundary; close errors cannot replace this throw.
    c->control = control->parent;
    return_error(c, control->error);
    c->control = saved;
}
static void completion_cleanup(LmdCompiler* c, LmdControl* target) {
    LmdCompletion* saved = c->completion;
    LmdControl* saved_control = c->control;
    MIR_reg_t saved_eval = c->eval_env; NameScope* saved_scope = c->eval_scope;
    for (LmdCompletion* ctx = saved; ctx; ctx = ctx->parent) {
        if (target) {
            bool exits = false;
            for (LmdControl* outer = ctx->control; outer; outer = outer->parent)
                if (outer == target) { exits = true; break; }
            if (!exits) break;
        }
        release_iterators(c, ctx->control);
        c->completion = ctx->parent; c->control = ctx->control;
        c->eval_env = ctx->eval_env; c->eval_scope = ctx->eval_scope;
        statement(c, ctx->finalizer);
    }
    c->completion = saved; c->control = saved_control;
    c->eval_env = saved_eval; c->eval_scope = saved_scope;
}
static void return_value(LmdCompiler* c, LmdValue value) {
    if (c->completion) {
        // The return value is evaluated before finally, which may overwrite its source binding.
        value = box(c, value);
        completion_cleanup(c, NULL);
    }
    release_iterators(c);
    MIR_reg_t result = c->function->native
        ? scalar_reg(c, value, c->function->returns, c->function->integer)
        : box(c, value).reg;
    if (c->function->home && ((AstMethodNode*)c->function->ast)->kind == AstMethodNode::JS_METHOD_CONSTRUCTOR) {
        MIR_reg_t receiver = c->receiver_cell ? em_load_at(&c->em,
            em_array_element_address(&c->em, c->receiver_cell, constant(c, 0), 8), 0, MIR_T_I64, "constructor_receiver") : c->receiver;
        result = em_call_3(&c->em, "mvp_lmd_constructor_result", MIR_T_I64,
            MIR_T_I64, reg(c, result), MIR_T_I64, reg(c, receiver),
            MIR_T_I64, integer(c, c->function->home->ast->superclass != NULL), true);
    }
    em_stage_function_return(&c->em, reg(c, result));
}
static void fail(LmdCompiler* c, int kind, AstNode* n, const char* detail = NULL) {
    MIR_reg_t error = em_call_3(&c->em, "mvp_lmd_fail", MIR_T_I64, MIR_T_I64,
        integer(c, kind), MIR_T_I64, integer(c, n ? n->source_span.start_byte : 0),
        MIR_T_P, relocated(c, (uint64_t)detail), true);
    return_error(c, error);
}
static void check_error(LmdCompiler* c, MIR_reg_t result) {
    MIR_label_t ok = label(c);
    MIR_reg_t tag = op(c, MIR_URSH, reg(c, result), integer(c, 56));
    branch(c, MIR_BNE, ok, reg(c, tag), integer(c, LMD_TYPE_ERROR));
    return_error(c, result); put_label(c, ok);
}

struct LmdLoopInterrupt {
    LmdCompiler* compiler;
    MIR_reg_t remaining;
    explicit LmdLoopInterrupt(LmdCompiler* c)
        : compiler(c), remaining(constant(c, 1024)) {}
    void poll() {
        LmdCompiler* c = compiler;
        MIR_label_t ready = label(c);
        move(c, remaining, reg(c, op(c, MIR_SUB, reg(c, remaining), integer(c, 1))));
        branch(c, MIR_BNE, ready, reg(c, remaining), integer(c, 0));
        move(c, remaining, integer(c, 1024));
        // D7.4.3: pure compiled loops need a completion boundary after SIGPROF too.
        check_error(c, em_call_0(&c->em, "mvp_lmd_execution_interrupt_status", MIR_T_I64, true));
        put_label(c, ready);
    }
};
static MIR_reg_t payload(LmdCompiler* c, MIR_reg_t value) {
    return op(c, MIR_AND, reg(c, value), integer(c, ITEM_INT_PAYLOAD_MASK));
}
static MIR_reg_t tag(LmdCompiler* c, LmdValue value) {
    unsigned k = semantic(value);
    if (value.number_present) {
        MIR_reg_t result = constant(c, LMD_TYPE_UNDEFINED);
        MIR_label_t done = label(c);
        branch_truth(c, done, value.number_present, false);
        move(c, result, integer(c, LMD_TYPE_FLOAT)); put_label(c, done); return result;
    }
    if (k && !(k & (k - 1))) {
        TypeId tid = k == K_NUMBER ? LMD_TYPE_FLOAT : k == K_STRING ? LMD_TYPE_STRING :
            k == K_BOOL ? LMD_TYPE_BOOL : k == K_NULL ? LMD_TYPE_NULL :
            k == K_UNDEFINED ? LMD_TYPE_UNDEFINED : k == K_ARRAY ? LMD_TYPE_ARRAY :
            k == K_TYPED_ARRAY ? LMD_TYPE_ARRAY_NUM : k == K_BIGINT ? LMD_TYPE_DECIMAL : k == K_SYMBOL ? LMD_TYPE_SYMBOL :
            k == K_OBJECT || k == K_MAP ? LMD_TYPE_MAP : LMD_TYPE_FUNC;
        return constant(c, tid);
    }
    MIR_reg_t result = em_new_reg(&c->em, "type", MIR_T_I64);
    MIR_label_t numeric = label(c), done = label(c);
    MIR_reg_t mask = op(c, MIR_AND, reg(c, value.reg), integer(c, ITEM_DBL_MASK));
    branch_truth(c, numeric, mask);
    move(c, result, reg(c, op(c, MIR_URSH, reg(c, value.reg), integer(c, 56))));
    // INT is a runtime subtype; primitive dispatch still sees JS Number.
    branch(c, MIR_BEQ, numeric, reg(c, result), integer(c, LMD_TYPE_INT));
    branch_truth(c, done, result);
    branch(c, MIR_BEQ, done, reg(c, value.reg), integer(c, 0));
    move(c, result, reg(c, em_load_at(&c->em, value.reg, 0, MIR_T_U8, "container_type")));
    jump(c, done);
    put_label(c, numeric); move(c, result, integer(c, LMD_TYPE_FLOAT));
    put_label(c, done); return result;
}
static MIR_reg_t cold_box(void* owner, MIR_reg_t value) {
    LmdCompiler* c = (LmdCompiler*)owner;
    int id = em_scalar_home_new(&c->em);
    MIR_reg_t home = em_materialize_frame_ref(&c->em, em_scalar_home_ref(&c->em, id));
    MIR_reg_t r = em_store_f64_home(&c->em, value, home);
    em_scalar_home_bind(&c->em, id, r); return r;
}
static MIR_reg_t cold_unbox(void* owner, MIR_reg_t item) {
    LmdCompiler* c = (LmdCompiler*)owner;
    MIR_reg_t result = em_new_reg(&c->em, "numeric_item", MIR_T_D);
    MIR_label_t floating = label(c), done = label(c);
    MIR_reg_t type = op(c, MIR_URSH, reg(c, item), integer(c, 56));
    // packed integers need no Float sentinel or payload-pointer checks.
    branch(c, MIR_BNE, floating, reg(c, type), integer(c, LMD_TYPE_INT));
    em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_I2D, reg(c, result),
        reg(c, em_unbox_finite_int_item(&c->em, item))));
    jump(c, done); put_label(c, floating);
    MIR_reg_t value = em_unbox_f64_noninline_item(&c->em, c,
        [](void* owner, MIR_reg_t item) -> MIR_reg_t {
            LmdCompiler* c = (LmdCompiler*)owner;
            return em_load_at(&c->em, payload(c, item), 0, MIR_T_D, "wide_number");
        }, item);
    move(c, result, reg(c, value), true); put_label(c, done); return result;
}
static LmdValue box(LmdCompiler* c, LmdValue value) {
    if (is_boxed(value)) return value;
    if (value.number_present) {
        MIR_reg_t result = constant(c, ITEM_JS_UNDEFINED);
        MIR_label_t done = label(c);
        branch_truth(c, done, value.number_present, false);
        LmdValue present = value; present.kind = K_NUMBER; present.number_present = 0;
        move(c, result, reg(c, box(c, present).reg));
        put_label(c, done); return boxed(c, result, K_NUMBER | K_UNDEFINED);
    }
    if (value.literal && value.range.state == 1)
        return boxed(c, constant(c, i2it((int64_t)value.number)), K_NUMBER);
    if (value.integer) return boxed(c, em_box_finite_int_item(&c->em, value.reg), K_NUMBER);
    if (value.kind == K_NUMBER && value.literal) {
        double* literal = (double*)pool_alloc(c->program->frontend->pool, sizeof(double));
        *literal = value.number;
        return boxed(c, relocated_constant(c, lambda_float_ptr_to_item(literal).item), K_NUMBER);
    }
    if (value.kind == K_NUMBER)
        return boxed(c, em_box_f64_to_item(&c->em, c, cold_box, value.reg), K_NUMBER);
    if (value.kind == K_BOOL)
        return boxed(c, op(c, MIR_OR, reg(c, value.reg), integer(c, (uint64_t)LMD_TYPE_BOOL << 56)), K_BOOL);
    return boxed(c, value.reg, value.kind);
}

static MIR_reg_t coerce_noninline_number(void* owner, MIR_reg_t item) {
    LmdCompiler* c = (LmdCompiler*)owner;
    MIR_reg_t tid = op(c, MIR_URSH, reg(c, item), integer(c, 56));
    MIR_reg_t result = em_new_reg(&c->em, "converted_number", MIR_T_D);
    MIR_label_t numeric = label(c), done = label(c);
    branch(c, MIR_BEQ, numeric, reg(c, tid), integer(c, LMD_TYPE_INT));
    branch(c, MIR_BEQ, numeric, reg(c, tid), integer(c, LMD_TYPE_FLOAT));
    TypeId types[] = {LMD_TYPE_STRING, LMD_TYPE_BOOL, LMD_TYPE_NULL, LMD_TYPE_UNDEFINED};
    MIR_label_t cases[4];
    // library coercion already handles primitives; retain one uncommon adapter after the numeric guard.
    int case_count = c->program->library_active ? 0 : 4;
    for (int i = 0; i < case_count; i++) {
        cases[i] = label(c); branch(c, MIR_BEQ, cases[i], reg(c, tid), integer(c, types[i]));
    }
    if (c->program->bigints && !c->program->library_active) {
        MIR_label_t other = label(c);
        branch(c, MIR_BNE, other, reg(c, tid), integer(c, LMD_TYPE_DECIMAL));
        fail(c, LMD_MVP_TYPE, NULL); put_label(c, other);
    }
    if (c->program->library_active) {
        MIR_reg_t converted = em_call_2(&c->em, c->program->coercion_callbacks ?
            "mvp_lmd_primitive_to_number" : "mvp_lmd_primitive_to_number_fixed", MIR_T_I64,
            MIR_T_I64, reg(c, item), MIR_T_I64, integer(c, 0), true);
        // keep the uncommon object-conversion decoder out of every numeric loop's MIR body.
        check_error(c, converted);
        move(c, result, reg(c, em_call_1(&c->em, "it2d", MIR_T_D,
            MIR_T_I64, reg(c, converted), true)), true); jump(c, done);
    } else fail(c, LMD_MVP_CAPABILITY, NULL);
    put_label(c, numeric); move(c, result, reg(c, cold_unbox(c, item)), true); jump(c, done);
    for (int i = 0; i < case_count; i++) {
        put_label(c, cases[i]); MIR_reg_t r;
        if (i == 0) r = em_call_1(&c->em, "mvp_lmd_string_to_number", MIR_T_D,
            MIR_T_P, reg(c, payload(c, item)), true);
        else if (i == 1) r = to_number(c, {payload(c, item), K_BOOL});
        else r = to_number(c, number(c, i == 2 ? 0 : NAN));
        move(c, result, reg(c, r), true); jump(c, done);
    }
    put_label(c, done); return result;
}
static MIR_reg_t to_number(LmdCompiler* c, LmdValue value) {
    // integer optional lanes keep absence separate until JS numeric coercion needs NaN.
    if (value.number_present) {
        if (!value.integer) return value.reg;
        MIR_reg_t result = to_number(c, number(c, NAN));
        MIR_label_t done = label(c);
        branch_truth(c, done, value.number_present, false);
        LmdValue present = value; present.kind = K_NUMBER; present.number_present = 0;
        move(c, result, reg(c, to_number(c, present)), true);
        put_label(c, done); return result;
    }
    if (!is_boxed(value) && value.kind == K_NUMBER && !value.integer) return value.reg;
    if (value.literal) {
        MIR_reg_t r = em_new_reg(&c->em, "number_literal", MIR_T_D);
        move(c, r, MIR_new_double_op(c->em.ctx, value.number), true); return r;
    }
    if (value.integer || (!is_boxed(value) && value.kind == K_BOOL)) {
        MIR_reg_t r = em_new_reg(&c->em, "boolean_number", MIR_T_D);
        em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_I2D, reg(c, r), reg(c, value.reg))); return r;
    }
    value = box(c, value);
    unsigned k = semantic(value);
    if (k == K_NUMBER) return em_unbox_f64_item(&c->em, c, cold_unbox, value.reg);
    if (k == (K_NUMBER | K_UNDEFINED)) {
        MIR_reg_t result = to_number(c, number(c, NAN));
        MIR_label_t done = label(c);
        branch(c, MIR_BEQ, done, reg(c, value.reg), integer(c, ITEM_JS_UNDEFINED));
        move(c, result, reg(c, em_unbox_f64_item(&c->em, c, cold_unbox, value.reg)), true);
        put_label(c, done); return result;
    }
    if (k == K_STRING) return em_call_1(&c->em, "mvp_lmd_string_to_number", MIR_T_D,
        MIR_T_P, reg(c, payload(c, value.reg)), true);
    if (k == K_NULL || k == K_UNDEFINED) return to_number(c, number(c, k == K_NULL ? 0 : NAN));
    // consume the shared inline-number guard once; only other encodings need JS coercion.
    return em_unbox_f64_item(&c->em, c, coerce_noninline_number, value.reg);
}
static MIR_reg_t truth(LmdCompiler* c, LmdValue v) {
    unsigned k = semantic(v);
    if (v.number_present) {
        LmdValue present = v; present.kind = K_NUMBER; present.number_present = 0;
        return op(c, MIR_AND, reg(c, v.number_present), reg(c, truth(c, present)));
    }
    if (k == K_NUMBER) {
        if (v.integer) return op(c, MIR_NE, reg(c, v.reg), integer(c, 0));
        MIR_reg_t d = to_number(c, v);
        MIR_reg_t nonzero = op(c, MIR_DNE, reg(c, d), MIR_new_double_op(c->em.ctx, 0));
        return op(c, MIR_AND, reg(c, nonzero), reg(c, op(c, MIR_DEQ, reg(c, d), reg(c, d))));
    }
    if (k == K_BIGINT) return op(c, MIR_EQ,
        reg(c, em_call_1(&c->em, "bigint_is_zero", MIR_T_I64, MIR_T_I64, reg(c, v.reg), true)), integer(c, 0));
    if (k == K_BOOL) return is_boxed(v) ? payload(c, v.reg) : v.reg;
    if (k == K_NULL || k == K_UNDEFINED) return constant(c, 0);
    if (k == K_ARRAY || k == K_TYPED_ARRAY || k == K_FUNCTION || k == K_OBJECT || k == K_MAP) return constant(c, 1);
    if (k == K_STRING) return op(c, MIR_NE,
        reg(c, em_load_at(&c->em, payload(c, v.reg), offsetof(String, len), MIR_T_U32, "string_length")), integer(c, 0));
    constexpr unsigned falsy = K_NUMBER | K_BIGINT | K_STRING | K_BOOL | K_NULL | K_UNDEFINED;
    if (k && !(k & falsy)) return constant(c, 1);
    if (k && !(k & ~(K_NULL | K_UNDEFINED))) return constant(c, 0);
    if (k && !(k & ~(K_BOOL | K_NULL | K_UNDEFINED)))
        return op(c, MIR_EQ, reg(c, v.reg), integer(c, ITEM_TRUE));
    // every object is truthy; scalar tags suffice without decoding a container header.
    MIR_reg_t tid = op(c, MIR_URSH, reg(c, v.reg), integer(c, 56));
    MIR_reg_t result = em_new_reg(&c->em, "truth", MIR_T_I64);
    MIR_label_t done = label(c), numeric = label(c), string = label(c), boolean = label(c);
    move(c, result, integer(c, 0));
    if (k & K_BOOL) branch(c, MIR_BEQ, boolean, reg(c, tid), integer(c, LMD_TYPE_BOOL));
    if (k & K_NULL) branch(c, MIR_BEQ, done, reg(c, tid), integer(c, LMD_TYPE_NULL));
    if (k & K_UNDEFINED) branch(c, MIR_BEQ, done, reg(c, tid), integer(c, LMD_TYPE_UNDEFINED));
    if (k & K_NUMBER) {
        branch(c, MIR_BEQ, numeric, reg(c, tid), integer(c, LMD_TYPE_INT));
        branch(c, MIR_BEQ, numeric, reg(c, tid), integer(c, LMD_TYPE_FLOAT));
        branch_truth(c, numeric, op(c, MIR_AND, reg(c, v.reg), integer(c, ITEM_DBL_MASK)));
    }
    if (k & K_STRING) branch(c, MIR_BEQ, string, reg(c, tid), integer(c, LMD_TYPE_STRING));
    if (c->program->bigints && (k & K_BIGINT)) {
        MIR_label_t other = label(c);
        branch(c, MIR_BNE, other, reg(c, tid), integer(c, LMD_TYPE_DECIMAL));
        move(c, result, reg(c, truth(c, boxed(c, v.reg, K_BIGINT)))); jump(c, done); put_label(c, other);
    }
    move(c, result, integer(c, 1)); jump(c, done);
    const unsigned kinds[] = {K_NUMBER, K_STRING, K_BOOL};
    MIR_label_t labels[] = {numeric, string, boolean};
    for (int i = 0; i < 3; i++) {
        put_label(c, labels[i]);
        if (k & kinds[i]) { move(c, result, reg(c, truth(c, {v.reg, kinds[i] | K_BOXED}))); jump(c, done); }
    }
    put_label(c, done); return result;
}
static MIR_reg_t nullish(LmdCompiler* c, LmdValue v) {
    if (!(semantic(v) & (K_NULL | K_UNDEFINED))) return constant(c, 0);
    MIR_reg_t t = tag(c, v);
    return op(c, MIR_OR, reg(c, op(c, MIR_EQ, reg(c, t), integer(c, LMD_TYPE_NULL))),
        reg(c, op(c, MIR_EQ, reg(c, t), integer(c, LMD_TYPE_UNDEFINED))));
}
static void branch_condition(LmdCompiler* c, AstNode* node, MIR_label_t target, bool yes) {
    // a condition consumes truth directly; short-circuit operands need no boxed merge.
    if (node->node_type == AST_NODE_UNARY && ((AstUnaryNode*)node)->op == OPERATOR_NOT) {
        branch_condition(c, ((AstUnaryNode*)node)->operand, target, !yes); return;
    }
    if (node->node_type == AST_NODE_BINARY) {
        AstBinaryNode* binary = (AstBinaryNode*)node;
        if (binary->op == OPERATOR_AND || binary->op == OPERATOR_OR) {
            bool skip_on = binary->op == OPERATOR_OR;
            MIR_label_t skip = skip_on == yes ? target : label(c);
            branch_condition(c, binary->left, skip, skip_on);
            branch_condition(c, binary->right, target, yes);
            if (skip != target) put_label(c, skip);
            return;
        }
    }
    branch_truth(c, target, truth(c, expression(c, node)), yes);
}
static LmdValue text(LmdCompiler* c, const char* bytes) {
    String* s = name_pool_create_len(c->program->frontend->name_pool, bytes, strlen(bytes));
    return boxed(c, relocated_constant(c, s2it(s)), K_STRING);
}
static LmdValue to_string(LmdCompiler* c, LmdValue v, bool explicit_string = false) {
    unsigned k = semantic(v);
    if (k == K_STRING) return box(c, v);
    if (k == K_ARRAY) {
        MIR_reg_t result = em_call_2(&c->em, c->program->coercion_callbacks ?
            "mvp_lmd_primitive_to_string" : "mvp_lmd_primitive_to_string_fixed", MIR_T_I64,
            MIR_T_I64, reg(c, box(c, v).reg), MIR_T_I64, integer(c, c->program->library_active), true);
        check_error(c, result); return boxed(c, result, K_STRING);
    }
    if (k == K_BIGINT) {
        MIR_reg_t result = em_call_2(&c->em, "mvp_lmd_bigint_to_string", MIR_T_I64,
            MIR_T_I64, reg(c, box(c, v).reg), MIR_T_D, MIR_new_double_op(c->em.ctx, 10), true);
        check_error(c, result); return boxed(c, result, K_STRING);
    }
    if (k == K_NUMBER) {
        MIR_reg_t r = em_call_1(&c->em, "mvp_lmd_number_to_string", MIR_T_I64, MIR_T_D,
            reg(c, to_number(c, v)), true); check_error(c, r); return boxed(c, r, K_STRING);
    }
    if (k == K_NULL || k == K_UNDEFINED) return text(c, k == K_NULL ? "null" : "undefined");
    if (k == K_BOOL) {
        MIR_reg_t result = em_new_reg(&c->em, "boolean_string", MIR_T_I64);
        MIR_label_t done = label(c);
        move(c, result, reg(c, text(c, "false").reg));
        branch_truth(c, done, truth(c, v), false);
        move(c, result, reg(c, text(c, "true").reg));
        put_label(c, done); return boxed(c, result, K_STRING);
    }
    v = box(c, v);
    MIR_reg_t result = em_new_reg(&c->em, "primitive_string", MIR_T_I64);
    MIR_label_t done = label(c);
    move(c, result, reg(c, v.reg));
    if (k & K_STRING) branch(c, MIR_BEQ, done, reg(c, tag(c, v)), integer(c, LMD_TYPE_STRING));
    // keep dynamic coercion out of numeric loops while preserving each unit's object boundary.
    MIR_reg_t converted = em_call_2(&c->em, c->program->coercion_callbacks ?
        "mvp_lmd_primitive_to_string" : "mvp_lmd_primitive_to_string_fixed", MIR_T_I64,
        MIR_T_I64, reg(c, v.reg), MIR_T_I64, integer(c, c->program->library_active | (explicit_string ? 2 : 0)), true);
    check_error(c, converted); move(c, result, reg(c, converted));
    put_label(c, done); return boxed(c, result, K_STRING);
}
static MIR_reg_t integer_lane(LmdCompiler* c, MIR_reg_t d, double lower, double upper,
        MIR_label_t miss, bool exact) {
    branch_truth(c, miss, op(c, MIR_DGE, reg(c, d), MIR_new_double_op(c->em.ctx, lower)), false);
    branch_truth(c, miss, op(c, MIR_DLE, reg(c, d), MIR_new_double_op(c->em.ctx, upper)), false);
    MIR_reg_t i = em_new_reg(&c->em, "integer", MIR_T_I64);
    em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_D2I, reg(c, i), reg(c, d)));
    if (exact) {
        MIR_reg_t round = em_new_reg(&c->em, "integer_roundtrip", MIR_T_D);
        em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_I2D, reg(c, round), reg(c, i)));
        branch_truth(c, miss, op(c, MIR_DEQ, reg(c, d), reg(c, round)), false);
    }
    return i;
}
static MIR_reg_t int32(LmdCompiler* c, LmdValue v) {
    materialize_integer_operand(c, &v);
    if (v.integer) {
        MIR_reg_t result = em_new_reg(&c->em, "int32", MIR_T_I64);
        em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_EXT32, reg(c, result), reg(c, v.reg)));
        return result;
    }
    MIR_reg_t d = to_number(c, v);
    MIR_label_t zero = label(c), done = label(c), slow = label(c), narrow = label(c);
    MIR_reg_t result = em_new_reg(&c->em, "int32", MIR_T_I64);
    // truncating finite bounded Numbers before EXT32 is exactly ToInt32, including fractions.
    move(c, result, reg(c, integer_lane(c, d, -9007199254740992.0, 9007199254740992.0, slow, false)));
    jump(c, narrow); put_label(c, slow);
    MIR_reg_t bounded = em_call_2(&c->em, "fmod", MIR_T_D, MIR_T_D, reg(c, d),
        MIR_T_D, MIR_new_double_op(c->em.ctx, 4294967296.0), true);
    branch_truth(c, zero, op(c, MIR_DEQ, reg(c, bounded), reg(c, bounded)), false);
    em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_D2I, reg(c, result), reg(c, bounded)));
    put_label(c, narrow);
    em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_EXT32, reg(c, result), reg(c, result)));
    jump(c, done); put_label(c, zero); move(c, result, integer(c, 0)); put_label(c, done); return result;
}

static LmdValue binary_value(LmdCompiler* c, Operator operation, LmdValue left, LmdValue right);
static bool compact_property_dispatch(LmdCompiler* c);
static LmdValue stable_item(LmdCompiler* c, MIR_reg_t value);
static LmdValue equal(LmdCompiler* c, LmdValue left, LmdValue right, bool loose) {
    if (!loose && (semantic(left) == K_NULL || semantic(right) == K_NULL ||
            semantic(left) == K_UNDEFINED || semantic(right) == K_UNDEFINED))
        return {op(c, MIR_EQ, reg(c, box(c, left).reg), reg(c, box(c, right).reg)), K_BOOL};
    if (left.integer && right.integer) {
        MIR_reg_t result = op(c, MIR_EQ, reg(c, left.reg), reg(c, right.reg));
        if (left.number_present || right.number_present) {
            // absent payloads are zero; equality also requires matching presence.
            MIR_reg_t lp = left.number_present ? left.number_present : constant(c, 1);
            MIR_reg_t rp = right.number_present ? right.number_present : constant(c, 1);
            result = op(c, MIR_AND, reg(c, result), reg(c, op(c, MIR_EQ, reg(c, lp), reg(c, rp))));
        }
        return {result, K_BOOL};
    }
    if ((left.number_present || right.number_present) &&
            (left.number_present || semantic(left) == K_NUMBER) &&
            (right.number_present || semantic(right) == K_NUMBER)) {
        // absent numeric lanes coerce to NaN; equality additionally admits two absent values.
        MIR_reg_t result = op(c, MIR_DEQ, reg(c, to_number(c, left)), reg(c, to_number(c, right)));
        if (left.number_present && right.number_present) {
            MIR_reg_t present = op(c, MIR_OR, reg(c, left.number_present), reg(c, right.number_present));
            result = op(c, MIR_OR, reg(c, result), reg(c, op(c, MIR_EQ, reg(c, present), integer(c, 0))));
        }
        return {result, K_BOOL};
    }
    if (semantic(left) == K_NUMBER && semantic(right) == K_NUMBER)
        return {op(c, MIR_DEQ, reg(c, to_number(c, left)), reg(c, to_number(c, right))), K_BOOL};
    left = box(c, left); right = box(c, right);
    MIR_reg_t result = em_new_reg(&c->em, "equal", MIR_T_I64);
    MIR_label_t same = label(c), numeric = label(c), strings = label(c), done = label(c);
    MIR_label_t coerce = loose && c->program->library_active ? label(c) : NULL;
    if (semantic(left) & semantic(right) & K_NUMBER) {
        // canonical integer Items compare directly; mixed numeric encodings retain Number equality below.
        MIR_label_t general = label(c);
        for (LmdValue value : {left, right})
            branch(c, MIR_BNE, general, reg(c, op(c, MIR_URSH, reg(c, value.reg), integer(c, 56))), integer(c, LMD_TYPE_INT));
        move(c, result, reg(c, op(c, MIR_EQ, reg(c, left.reg), reg(c, right.reg)))); jump(c, done);
        put_label(c, general);
    }
    MIR_reg_t lt = tag(c, left), rt = tag(c, right);
    move(c, result, integer(c, 0));
    branch(c, MIR_BEQ, same, reg(c, lt), reg(c, rt));
    if (loose) {
        MIR_reg_t ln = nullish(c, left), rn = nullish(c, right);
        MIR_reg_t both_null = op(c, MIR_AND, reg(c, ln), reg(c, rn));
        move(c, result, reg(c, both_null)); branch_truth(c, done, result);
        branch_truth(c, done, op(c, MIR_OR, reg(c, ln), reg(c, rn)));
        // physical container kinds all participate in JS object identity (S1.11).
        MIR_reg_t objects[2] = {constant(c, 0), constant(c, 0)};
        MIR_reg_t types[2] = {lt, rt};
        const TypeId object_types[] = {LMD_TYPE_ARRAY, LMD_TYPE_ARRAY_NUM, LMD_TYPE_MAP, LMD_TYPE_FUNC};
        for (int i = 0; i < 2; i++) for (TypeId type : object_types)
            move(c, objects[i], reg(c, op(c, MIR_OR, reg(c, objects[i]),
                reg(c, op(c, MIR_EQ, reg(c, types[i]), integer(c, type))))));
        branch_truth(c, done, op(c, MIR_AND, reg(c, objects[0]), reg(c, objects[1])));
        // conversion covers the complete admitted Boolean/Number/String primitive domain.
        const TypeId primitive_types[] = {LMD_TYPE_BOOL, LMD_TYPE_FLOAT, LMD_TYPE_STRING};
        for (TypeId t : primitive_types) {
            MIR_label_t next = label(c);
            branch(c, MIR_BNE, next, reg(c, lt), integer(c, t));
            branch(c, MIR_BEQ, numeric, reg(c, rt), integer(c, LMD_TYPE_BOOL));
            branch(c, MIR_BEQ, numeric, reg(c, rt), integer(c, LMD_TYPE_FLOAT));
            branch(c, MIR_BEQ, numeric, reg(c, rt), integer(c, LMD_TYPE_STRING));
            if (coerce) jump(c, coerce); else fail(c, LMD_MVP_CAPABILITY, NULL);
            put_label(c, next);
        }
        if (coerce) jump(c, coerce); else fail(c, LMD_MVP_CAPABILITY, NULL);
    }
    jump(c, done);
    if (coerce) {
        put_label(c, coerce);
        // keep primitive/identity fast paths; reentry is needed only at object coercion.
        MIR_reg_t value = em_call_3(&c->em, "mvp_lmd_dynamic_binary", MIR_T_I64,
            MIR_T_I64, integer(c, OPERATOR_EQ), MIR_T_I64, reg(c, left.reg), MIR_T_I64, reg(c, right.reg), true);
        check_error(c, value);
        move(c, result, reg(c, op(c, MIR_AND, reg(c, value), integer(c, 1)))); jump(c, done);
    }
    put_label(c, same);
    branch(c, MIR_BEQ, numeric, reg(c, lt), integer(c, LMD_TYPE_FLOAT));
    branch(c, MIR_BEQ, strings, reg(c, lt), integer(c, LMD_TYPE_STRING));
    move(c, result, reg(c, op(c, MIR_EQ, reg(c, left.reg), reg(c, right.reg)))); jump(c, done);
    put_label(c, numeric);
    move(c, result, reg(c, op(c, MIR_DEQ, reg(c, to_number(c, left)), reg(c, to_number(c, right))))); jump(c, done);
    put_label(c, strings);
    // equality can reject ASCII length mismatches without computing lexical order.
    MIR_reg_t matches = em_call_2(&c->em, "js_string_equal", MIR_T_I64,
        MIR_T_I64, reg(c, left.reg), MIR_T_I64, reg(c, right.reg), true);
    move(c, result, reg(c, matches));
    put_label(c, done); return {result, K_BOOL};
}
// keep guarded integer results as Items so an overflowing edge can widen in the same body.
static bool integer_binary(LmdCompiler* c, Operator operation, LmdValue left,
        LmdValue right, LmdValue* out) {
    MirNumericOpPlan plan = {};
    if (left.number_present || right.number_present) return false;
    if (!em_numeric_op_plan(operation, &plan, true) ||
            (!plan.is_comparison && operation != OPERATOR_ADD && operation != OPERATOR_SUB &&
             operation != OPERATOR_MOD)) return false;
    if ((!left.integer && !is_boxed(left)) || (!right.integer && !is_boxed(right)) ||
            !(semantic(left) & semantic(right) & K_NUMBER)) return false;
    MIR_label_t miss = label(c), done = label(c);
    MIR_reg_t result = em_new_reg(&c->em, "integer_result", MIR_T_I64);
    LmdValue operands[] = {left, right};
    MIR_reg_t ints[2];
    for (int i = 0; i < 2; i++) {
        if (operands[i].integer) ints[i] = operands[i].reg;
        else {
            MIR_reg_t type = op(c, MIR_URSH, reg(c, operands[i].reg), integer(c, 56));
            branch(c, MIR_BNE, miss, reg(c, type), integer(c, LMD_TYPE_INT));
            ints[i] = em_unbox_finite_int_item(&c->em, operands[i].reg);
        }
    }
    if (operation == OPERATOR_MOD) branch(c, MIR_BEQ, miss, reg(c, ints[1]), integer(c, 0));
    MIR_reg_t value = op(c, plan.i64_opcode, reg(c, ints[0]), reg(c, ints[1]));
    if (!plan.is_comparison) {
        if (operation == OPERATOR_MOD) {
            // a negative exact multiple has JS -0, which has no finite integer carrier.
            MIR_label_t nonzero = label(c);
            branch(c, MIR_BNE, nonzero, reg(c, value), integer(c, 0));
            branch(c, MIR_BLT, miss, reg(c, ints[0]), integer(c, 0)); put_label(c, nonzero);
        } else em_branch_int53_outside(&c->em, value, miss);
        value = em_box_finite_int_item(&c->em, value);
    }
    move(c, result, reg(c, value)); jump(c, done); put_label(c, miss);
    MIR_reg_t l = to_number(c, left), r = to_number(c, right);
    LmdValue slow = plan.helper_name ? LmdValue{em_call_2(&c->em, plan.helper_name, MIR_T_D,
        MIR_T_D, reg(c, l), MIR_T_D, reg(c, r), true), K_NUMBER} :
        LmdValue{op(c, plan.f64_opcode, reg(c, l), reg(c, r), plan.is_comparison ? MIR_T_I64 : MIR_T_D),
            plan.is_comparison ? K_BOOL : K_NUMBER};
    move(c, result, reg(c, plan.is_comparison ? slow.reg : box(c, slow).reg)); put_label(c, done);
    *out = plan.is_comparison ? LmdValue{result, K_BOOL} : boxed(c, result, K_NUMBER);
    return true;
}
static LmdValue primitive_operand(LmdCompiler* c, LmdValue operand, int hint) {
    if (!c->program->library_active ||
            !(semantic(operand) & (K_OBJECT | K_ARRAY | K_FUNCTION | K_MAP | K_TYPED_ARRAY))) return operand;
    MIR_reg_t original = box(c, operand).reg;
    MIR_reg_t value = em_new_reg(&c->em, "primitive", MIR_T_I64);
    move(c, value, reg(c, original));
    MIR_label_t ready = label(c);
    // all admitted objects use Lambda's direct-pointer lane; tagged primitives have no hooks.
    em_guard_container(&c->em, original, LMD_TYPE_RAW_POINTER, ready);
    MIR_reg_t converted = em_call_3(&c->em, c->program->coercion_callbacks ?
        "mvp_lmd_to_primitive" : "mvp_lmd_to_primitive_fixed", MIR_T_I64,
        MIR_T_I64, reg(c, original), MIR_T_I64, integer(c, hint),
        MIR_T_I64, integer(c, 1), true);
    check_error(c, converted); move(c, value, reg(c, converted)); put_label(c, ready);
    return boxed(c, value, K_UNDEFINED | K_NULL | K_BOOL | K_NUMBER | K_STRING |
        (c->program->bigints ? K_BIGINT : 0) | (c->program->symbols ? K_SYMBOL : 0));
}
static LmdValue binary_value(LmdCompiler* c, Operator operation, LmdValue left, LmdValue right) {
    unsigned left_kind = semantic(left), right_kind = semantic(right);
    MirNumericOpPlan plan = {};
    bool planned = em_numeric_op_plan(operation, &plan, true);
    // with one Number operand, relational comparison cannot select string
    // ordering. ToNumber owns the other operand's complete conversion once.
    bool number_comparison = planned && plan.is_comparison && !c->program->bigints &&
        (left_kind == K_NUMBER || right_kind == K_NUMBER);
    bool coercing_bigint_equality = (operation == OPERATOR_EQ || operation == OPERATOR_NE) &&
        ((left_kind | right_kind) & K_BIGINT) &&
        ((left_kind | right_kind) & (K_OBJECT | K_ARRAY | K_MAP | K_TYPED_ARRAY | K_FUNCTION));
    if (coercing_bigint_equality || (compact_property_dispatch(c) &&
            ((left_kind & (left_kind - 1)) || (right_kind & (right_kind - 1))) &&
            ((left_kind | right_kind) & (K_STRING | K_BIGINT | K_SYMBOL | K_OBJECT |
                K_ARRAY | K_FUNCTION | K_MAP | K_TYPED_ARRAY)))) {
        // unknown coercions otherwise clone every primitive arm; the shared bridge owns their order.
        MIR_reg_t value = em_call_3(&c->em, "mvp_lmd_dynamic_binary", MIR_T_I64,
            MIR_T_I64, integer(c, operation), MIR_T_I64, reg(c, box(c, left).reg),
            MIR_T_I64, reg(c, box(c, right).reg), true);
        check_error(c, value);
        return boxed(c, stable_item(c, value).reg, binary_kind(operation, K_ANY, K_ANY));
    }
    if (!number_comparison && operation != OPERATOR_EQ && operation != OPERATOR_NE &&
            operation != OPERATOR_JS_STRICT_EQ && operation != OPERATOR_JS_STRICT_NE &&
            operation != OPERATOR_IN && operation != OPERATOR_JS_INSTANCEOF) {
        bool numeric = operation != OPERATOR_ADD && operation != OPERATOR_LT &&
            operation != OPERATOR_LE && operation != OPERATOR_GT && operation != OPERATOR_GE;
        left = primitive_operand(c, left, operation == OPERATOR_ADD ? 0 : 1);
        if (numeric && (semantic(left) & K_SYMBOL) &&
                (right_kind & (K_OBJECT | K_ARRAY | K_FUNCTION | K_MAP | K_TYPED_ARRAY))) {
            // Symbol's high-byte tag is outside inline-double space; no container load is needed.
            MIR_label_t ready = label(c);
            MIR_reg_t type = op(c, MIR_URSH, reg(c, box(c, left).reg), integer(c, 56));
            branch(c, MIR_BNE, ready, reg(c, type), integer(c, LMD_TYPE_SYMBOL));
            fail(c, LMD_MVP_TYPE, NULL); put_label(c, ready);
            left.kind &= ~K_SYMBOL;
        }
        right = primitive_operand(c, right, operation == OPERATOR_ADD ? 0 : 1);
    }
    if (c->program->bigints && ((semantic(left) | semantic(right)) & K_BIGINT) &&
            !(operation == OPERATOR_ADD && ((semantic(left) | semantic(right)) & K_STRING))) {
        MIR_reg_t result = em_new_reg(&c->em, "bigint_result", MIR_T_I64);
        MIR_label_t big = label(c), done = label(c);
        bool definite = semantic(left) == K_BIGINT || semantic(right) == K_BIGINT;
        if (!definite) {
            branch(c, MIR_BEQ, big, reg(c, tag(c, left)), integer(c, LMD_TYPE_DECIMAL));
            branch(c, MIR_BEQ, big, reg(c, tag(c, right)), integer(c, LMD_TYPE_DECIMAL));
            LmdValue a = left, b = right; a.kind &= ~K_BIGINT; b.kind &= ~K_BIGINT;
            move(c, result, reg(c, box(c, binary_value(c, operation, a, b)).reg)); jump(c, done);
        }
        put_label(c, big);
        MIR_reg_t value = em_call_3(&c->em, "mvp_lmd_bigint_binary", MIR_T_I64,
            MIR_T_I64, reg(c, box(c, left).reg), MIR_T_I64, reg(c, box(c, right).reg),
            MIR_T_I64, integer(c, operation), true);
        check_error(c, value); move(c, result, reg(c, value)); put_label(c, done);
        return boxed(c, result, binary_kind(operation, semantic(left), semantic(right)));
    }
    if (operation == OPERATOR_EQ || operation == OPERATOR_NE ||
            operation == OPERATOR_JS_STRICT_EQ || operation == OPERATOR_JS_STRICT_NE) {
        LmdValue result = equal(c, left, right, operation == OPERATOR_EQ || operation == OPERATOR_NE);
        if (operation == OPERATOR_NE || operation == OPERATOR_JS_STRICT_NE)
            result.reg = op(c, MIR_XOR, reg(c, result.reg), integer(c, 1));
        return result;
    }
    if (operation == OPERATOR_ADD && ((semantic(left) | semantic(right)) & K_STRING)) {
        bool definite = semantic(left) == K_STRING || semantic(right) == K_STRING;
        MIR_reg_t result = em_new_reg(&c->em, "addition", MIR_T_I64);
        MIR_label_t strings = label(c), done = label(c);
        if (!definite) {
            MIR_reg_t lt = tag(c, left), rt = tag(c, right);
            branch(c, MIR_BEQ, strings, reg(c, lt), integer(c, LMD_TYPE_STRING));
            branch(c, MIR_BEQ, strings, reg(c, rt), integer(c, LMD_TYPE_STRING));
            LmdValue numeric_left = left, numeric_right = right;
            numeric_left.kind &= ~K_STRING; numeric_right.kind &= ~K_STRING;
            move(c, result, reg(c, box(c, binary_value(c, OPERATOR_ADD,
                numeric_left, numeric_right)).reg)); jump(c, done);
        }
        put_label(c, strings);
        LmdValue l = to_string(c, left), r = to_string(c, right);
        MIR_reg_t joined = em_call_2(&c->em, "mvp_lmd_string_concat", MIR_T_I64,
            MIR_T_I64, reg(c, l.reg), MIR_T_I64, reg(c, r.reg), true);
        check_error(c, joined); move(c, result, reg(c, joined)); put_label(c, done);
        return boxed(c, result, binary_kind(operation, semantic(left), semantic(right)));
    }
    if (planned && plan.is_comparison && ((semantic(left) & semantic(right)) & K_STRING)) {
        MIR_reg_t result = em_new_reg(&c->em, "relational", MIR_T_I64);
        MIR_label_t numeric = label(c), done = label(c);
        branch(c, MIR_BNE, numeric, reg(c, tag(c, left)), integer(c, LMD_TYPE_STRING));
        branch(c, MIR_BNE, numeric, reg(c, tag(c, right)), integer(c, LMD_TYPE_STRING));
        left = box(c, left); right = box(c, right);
        MIR_reg_t order = em_call_2(&c->em, "mvp_lmd_string_compare", MIR_T_I64,
            MIR_T_I64, reg(c, left.reg), MIR_T_I64, reg(c, right.reg), true);
        move(c, result, reg(c, op(c, plan.i64_opcode, reg(c, order), integer(c, 0)))); jump(c, done);
        put_label(c, numeric);
        move(c, result, reg(c, op(c, plan.f64_opcode, reg(c, to_number(c, left)), reg(c, to_number(c, right)))));
        put_label(c, done); return {result, K_BOOL};
    }
    if (planned) {
        bool integral = left.integer && right.integer && !left.number_present && !right.number_present;
        if (left.integer && right.integer && plan.is_comparison) {
            MIR_reg_t result = op(c, plan.i64_opcode, reg(c, left.reg), reg(c, right.reg));
            // undefined is unordered; the zero payload is only a storage convention.
            if (left.number_present) result = op(c, MIR_AND, reg(c, result), reg(c, left.number_present));
            if (right.number_present) result = op(c, MIR_AND, reg(c, result), reg(c, right.number_present));
            return {result, K_BOOL};
        }
        if (c->integer_bail && integral && !plan.is_comparison) {
            MIR_reg_t l = left.reg, r = right.reg, value;
            if (operation == OPERATOR_MUL) {
                bool right_factor = right.literal && right.number > 0;
                LmdValue factor = right_factor ? right : left;
                MIR_reg_t input = right_factor ? l : r;
                // admission requires a positive literal factor; guard before multiplying.
                uint64_t maximum = INT53_MAX / (uint64_t)factor.number;
                branch(c, MIR_UBGT, c->integer_bail, reg(c, input), integer(c, maximum));
            }
            if (operation == OPERATOR_DIV) {
                uint64_t divisor = (uint64_t)right.number;
                branch_truth(c, c->integer_bail, op(c, MIR_AND, reg(c, l), integer(c, divisor - 1)));
                unsigned shift = 0;
                for (; divisor > 1; divisor >>= 1) shift++;
                value = op(c, MIR_URSH, reg(c, l), integer(c, shift));
            } else value = op(c, plan.i64_opcode, reg(c, l), reg(c, r));
            // operands are nonnegative int53 values; add/sub intermediates fit i64.
            if (operation == OPERATOR_ADD || operation == OPERATOR_SUB)
                branch(c, MIR_UBGT, c->integer_bail, reg(c, value), integer(c, INT53_MAX));
            bool positive = operation == OPERATOR_ADD ? left.range.lower > 0 || right.range.lower > 0 :
                operation == OPERATOR_MUL ? left.range.lower > 0 && right.range.lower > 0 :
                operation == OPERATOR_DIV && left.range.lower > 0;
            return {value, K_NUMBER, false, 0, true, finite_range(positive ? 1 : 0, INT53_MAX)};
        }
        if (left.literal && right.literal && left.integer && right.integer &&
                (operation == OPERATOR_ADD || operation == OPERATOR_SUB || operation == OPERATOR_MUL))
            return number(c, operation == OPERATOR_ADD ? left.number + right.number :
                operation == OPERATOR_SUB ? left.number - right.number : left.number * right.number);
        LmdRange bounds = range_binary(operation, left.range, right.range);
        if (integral && bounds.state == 1 &&
                (operation == OPERATOR_ADD || operation == OPERATOR_SUB || operation == OPERATOR_MUL || operation == OPERATOR_MOD)) {
            return {op(c, plan.i64_opcode, reg(c, left.reg), reg(c, right.reg)), K_NUMBER, false, 0, true, bounds};
        }
        LmdValue integer_result;
        if (integer_binary(c, operation, left, right, &integer_result)) return integer_result;
        MIR_reg_t l = to_number(c, left), r = to_number(c, right);
        if (operation == OPERATOR_MOD && right.literal && right.number >= 1 &&
                right.number <= 9007199254740992.0 && right.number == trunc(right.number)) {
            uint64_t divisor = (uint64_t)right.number;
            if (!(divisor & (divisor - 1))) {
                MIR_label_t slow = label(c), done = label(c);
                MIR_reg_t result = em_new_reg(&c->em, "remainder", MIR_T_D);
                // positive exact integers admit masking; zero/negative/fractional values retain fmod's sign rules.
                MIR_reg_t i = integer_lane(c, l, 1, 9007199254740991.0, slow, true);
                MIR_reg_t bits = op(c, MIR_AND, reg(c, i), integer(c, divisor - 1));
                em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_I2D, reg(c, result), reg(c, bits)));
                jump(c, done); put_label(c, slow);
                move(c, result, reg(c, em_call_2(&c->em, plan.helper_name, MIR_T_D,
                    MIR_T_D, reg(c, l), MIR_T_D, reg(c, r), true)), true);
                put_label(c, done); return {result, K_NUMBER};
            }
        }
        if (operation == OPERATOR_DIV && right.literal && right.number >= 1 && isfinite(right.number)) {
            int exponent;
            if (frexp(right.number, &exponent) == 0.5)
                // division by a positive power of two has the same single rounding as exact scaling.
                return {op(c, MIR_DMUL, reg(c, l), MIR_new_double_op(c->em.ctx, 1.0 / right.number), MIR_T_D), K_NUMBER};
        }
        if (plan.helper_name) return {em_call_2(&c->em, plan.helper_name, MIR_T_D,
            MIR_T_D, reg(c, l), MIR_T_D, reg(c, r), true), K_NUMBER};
        return {op(c, plan.f64_opcode, reg(c, l), reg(c, r), plan.is_comparison ? MIR_T_I64 : MIR_T_D),
            plan.is_comparison ? K_BOOL : K_NUMBER};
    }
    if (operation == OPERATOR_JS_EXP) return {em_call_2(&c->em, "mvp_lmd_number_pow", MIR_T_D,
        MIR_T_D, reg(c, to_number(c, left)), MIR_T_D, reg(c, to_number(c, right)), true), K_NUMBER};
    MIR_reg_t l = int32(c, left), r = int32(c, right);
    MIR_insn_code_t code;
    switch (operation) {
    case OPERATOR_JS_BIT_AND: code = MIR_ANDS; break;
    case OPERATOR_JS_BIT_OR: code = MIR_ORS; break;
    case OPERATOR_JS_BIT_XOR: code = MIR_XORS; break;
    case OPERATOR_JS_LSHIFT: code = MIR_LSHS; break;
    case OPERATOR_JS_RSHIFT: code = MIR_RSHS; break;
    case OPERATOR_JS_URSHIFT: code = MIR_URSHS; break;
    default: mvp_lmd_program_diagnostic(c->program, NULL, "operator outside MVP scope"); return number(c, NAN);
    }
    if (operation == OPERATOR_JS_LSHIFT || operation == OPERATOR_JS_RSHIFT || operation == OPERATOR_JS_URSHIFT)
        r = op(c, MIR_AND, reg(c, r), integer(c, 31));
    MIR_reg_t bits = op(c, code, reg(c, l), reg(c, r));
    em_emit_insn(&c->em, MIR_new_insn(c->em.ctx,
        operation == OPERATOR_JS_URSHIFT ? MIR_UEXT32 : MIR_EXT32, reg(c, bits), reg(c, bits)));
    return {bits, K_NUMBER, false, 0, true, finite_range(
        operation == OPERATOR_JS_URSHIFT ? 0 : INT32_MIN,
        operation == OPERATOR_JS_URSHIFT ? UINT32_MAX : INT32_MAX)};
}
static MIR_reg_t module_slots(LmdCompiler* c) {
    return em_load_at(&c->em, c->unit, offsetof(MvpLmdProgram, slots), MIR_T_I64, "program_slots");
}
static LmdValue stable_item(LmdCompiler* c, MIR_reg_t value) {
    int home = em_scalar_home_new(&c->em);
    MIR_reg_t address = em_materialize_frame_ref(&c->em, em_scalar_home_ref(&c->em, home));
    MIR_reg_t result = em_adopt_scalar_item_value(&c->em, SCALAR_RETURN_F64, value, address);
    em_scalar_home_bind(&c->em, home, result); return boxed(c, result);
}
static MIR_reg_t binding_cell(LmdCompiler* c, LmdBinding* b) {
    if (!b->owner->id && b->entry->scope == ((AstScript*)c->program->frontend->ast_root)->global_vars)
        return b->owner == c->function ? b->reg : em_load_at(&c->em, module_slots(c),
            b->slot * sizeof(Item), MIR_T_I64, "global_lexical_cell");
    LmdInlineFrame activation = {}; activation.function = c->function; activation.self = c->self;
    for (LmdInlineFrame* frame = c->inlining ? c->inlining : &activation; frame;
            frame = frame->parent ? frame->parent : frame != &activation ? &activation : NULL) {
        if (frame == &activation && b->owner == c->function) return b->reg;
        if (!frame->self) continue;
        ArrayList* captures = frame->function->captures;
        for (int i = 0; captures && i < captures->length; i++) if (captures->data[i] == b) {
            MIR_reg_t env = em_load_at(&c->em, frame->self, offsetof(Function, closure_env), MIR_T_I64, "closure_env");
            return em_load_at(&c->em, env, (i + frame->function->lexical_receiver) * sizeof(Item), MIR_T_I64, "captured_cell");
        }
    }
    mvp_lmd_program_diagnostic(c->program, NULL, "missing closure cell"); return constant(c, ITEM_NULL);
}
static MIR_reg_t binding_item(LmdCompiler* c, LmdBinding* b) {
    if (b->ast_capture) {
        AstNode* definition = c->program->satellite_source->ast_index.functions[
            c->program->satellite_function_id].node;
        // self is the original callable on every entry, even when siblings share compiled code.
        MIR_reg_t value = em_call_3(&c->em, "js_interp_capture_read", MIR_T_I64,
            MIR_T_I64, reg(c, c->self), MIR_T_P, relocated(c, (uint64_t)definition),
            MIR_T_P, relocated(c, (uint64_t)b->satellite_entry), true);
        check_error(c, value); return value;
    }
    if (b->module_import) {
        MIR_reg_t value = em_call_1(&c->em, "js_module_binding_get", MIR_T_I64,
            MIR_T_P, relocated(c, (uint64_t)b->module_import), true);
        check_error(c, value); return value;
    }
    if (b->module_cell) {
        MIR_reg_t state = em_load_at(&c->em, c->unit, offsetof(MvpLmdProgram, module_state), MIR_T_I64, "module_state");
        return em_call_2(&c->em, "lambda_module_var_at", MIR_T_I64,
            MIR_T_P, reg(c, state), MIR_T_I64, integer(c, b->slot), false);
    }
    if (b->captured) {
        MIR_reg_t cell = binding_cell(c, b);
        return em_load_at(&c->em, em_array_element_address(&c->em, cell, constant(c, 0), 8),
            0, MIR_T_I64, "captured_value");
    }
    return !b->owner->id ? em_load_at(&c->em, module_slots(c),
        b->slot * sizeof(Item), MIR_T_I64, "program_value") : b->reg;
}
static MIR_reg_t eval_scratch(LmdCompiler* c, size_t size) {
    int slot = c->em.frame.plan.fixed_number_scratch_slots;
    c->em.frame.plan.fixed_number_scratch_slots += (int)((size + sizeof(uint64_t) - 1) / sizeof(uint64_t));
    return em_materialize_frame_ref(&c->em, em_fixed_number_scratch_ref(slot));
}
static MIR_reg_t eval_caller(LmdCompiler* c) {
    MIR_reg_t caller = eval_scratch(c, sizeof(JsInterpHostCaller));
    MIR_reg_t home = constant(c, ITEM_NULL), constructor = constant(c, ITEM_NULL);
    LmdFunction* owner = c->function;
    while (owner->ast && owner->ast->node_type == AST_NODE_ARROW_FUNC) owner = owner->parent;
    bool method = c->function->home || c->function->object_home || c->function->lexical_super;
    if (method) {
        home = em_call_2(&c->em, "mvp_lmd_function_home", MIR_T_I64,
            MIR_T_I64, reg(c, c->self), MIR_T_I64, integer(c, 0), true);
        check_error(c, home); boxed(c, home);
        if (owner->home && owner->id == owner->home->constructor_id) {
            constructor = em_call_2(&c->em, "mvp_lmd_function_home", MIR_T_I64,
                MIR_T_I64, reg(c, c->self), MIR_T_I64, integer(c, 1), true);
            check_error(c, constructor); boxed(c, constructor);
        }
    }
    AstNode* parent = owner->ast ? ast_index_parent(&c->program->frontend->ast_index, (AstNode*)owner->ast) : NULL;
    bool initializer = owner->object_home && parent &&
        (parent->node_type == AST_NODE_FIELD || parent->node_type == JS_AST_NODE_STATIC_BLOCK);
    // module eval inherits undefined this; Script eval inherits the realm global.
    MIR_reg_t receiver = c->receiver_cell ? em_load_at(&c->em,
        em_array_element_address(&c->em, c->receiver_cell, constant(c, 0), 8), 0, MIR_T_I64, "eval_this") :
        c->function->id ? c->receiver : c->program->source_module ? constant(c, ITEM_JS_UNDEFINED) :
        em_load_at(&c->em, module_slots(c),
            c->program->global_slot * sizeof(Item), MIR_T_I64, "eval_global_this");
    MIR_reg_t target = c->receiver_cell ? em_load_at(&c->em,
        em_array_element_address(&c->em, c->receiver_cell, constant(c, 1), 8), 0, MIR_T_I64, "eval_new_target") :
        c->function->id ? c->new_target : constant(c, ITEM_JS_UNDEFINED);
    em_store_at(&c->em, caller, offsetof(JsInterpHostCaller, script), MIR_T_I64, relocated_constant(c, (uint64_t)c->program->frontend));
    em_store_at(&c->em, caller, offsetof(JsInterpHostCaller, env), MIR_T_I64, c->eval_env);
    em_store_at(&c->em, caller, offsetof(JsInterpHostCaller, receiver), MIR_T_I64, receiver);
    em_store_at(&c->em, caller, offsetof(JsInterpHostCaller, new_target), MIR_T_I64, target);
    em_store_at(&c->em, caller, offsetof(JsInterpHostCaller, home_object), MIR_T_I64, home);
    em_store_at(&c->em, caller, offsetof(JsInterpHostCaller, class_constructor), MIR_T_I64, constructor);
    em_store_at(&c->em, caller, offsetof(JsInterpHostCaller, flags), MIR_T_U32,
        constant(c, (c->strict ? JS_INTERP_CALLER_STRICT : 0) |
            (c->parameter_initializer ? JS_INTERP_CALLER_PARAMETERS : 0) |
            (method ? JS_INTERP_CALLER_METHOD : 0) | (initializer ? JS_INTERP_CALLER_INITIALIZER : 0)));
    return caller;
}
static LmdValue eval_reference_operation(LmdCompiler* c, MIR_reg_t reference,
        int operation, MIR_reg_t key = 0, MIR_reg_t value = 0) {
    MIR_reg_t result = em_call_6(&c->em, "mvp_lmd_dynamic_reference", MIR_T_I64,
        MIR_T_P, reg(c, c->unit), MIR_T_P, reg(c, eval_caller(c)), MIR_T_P, reg(c, reference),
        MIR_T_I64, key ? reg(c, key) : integer(c, ITEM_NULL),
        MIR_T_I64, value ? reg(c, value) : integer(c, ITEM_JS_UNDEFINED),
        MIR_T_I64, integer(c, operation), true);
    check_error(c, result); return stable_item(c, result);
}
static LmdReference eval_reference(LmdCompiler* c, AstIdentNode* id) {
    LmdReference result = {};
    result.eval_reference = eval_scratch(c, sizeof(JsInterpHostReference));
    eval_reference_operation(c, result.eval_reference, JS_INTERP_REFERENCE_RESOLVE, relocated_constant(c, s2it(id->name)));
    return result;
}
static void check_tdz(LmdCompiler* c, LmdBinding* b, MIR_reg_t value, AstNode* site) {
    // a receiver cell has no lexical binding; its constructor state supplies the admission proof.
    if (!b || (b->entry->is_lexical && !b->entry->is_function_name_binding && !b->dominated) ||
            (b->entry->is_parameter && b->owner->complex_params)) {
        MIR_label_t ok = label(c);
        branch(c, MIR_BNE, ok, reg(c, value), integer(c, ITEM_JS_TDZ));
        const char* detail = NULL;
        if (b && b->entry->name) {
            String* name = b->entry->name;
            // retained compiler metadata outlives every escaped native entry.
            size_t size = (size_t)name->len + 48;
            char* text = (char*)pool_alloc(c->program->frontend->pool, size);
            if (text) {
                snprintf(text, size, "Cannot access '%.*s' before initialization", (int)name->len, name->chars);
                detail = text;
            }
        }
        fail(c, LMD_MVP_REFERENCE, site, detail); put_label(c, ok);
    }
}
static LmdValue read_local_value(LmdCompiler* c, LmdValue value, bool borrow_scalar = false);
static void scalar_field_write(LmdCompiler* c, LmdScalarField* field, LmdValue value);
static LmdScalarField* inline_slot(LmdCompiler* c, LmdBinding* binding) {
    for (LmdInlineFrame* frame = c->inlining; frame; frame = frame->parent)
        for (int i = 0; i < frame->count; i++) if (frame->bindings[i] == binding) return &frame->slots[i];
    return NULL;
}
static bool inside_loop(LmdCompiler* c) {
    for (LmdControl* control = c->control; control; control = control->parent)
        if (control->loop_target) return true;
    return false;
}
static bool compact_property_dispatch(LmdCompiler* c) {
    // generic receiver arms also multiply MIR liveness costs inside oversized loops.
    return c->program->dynamic_source && !c->inlining && c->em.reg_counter >= MVP_LMD_COMPACT_REGISTER_BUDGET;
}
static bool repeated_execution(LmdCompiler* c) {
    return c->function->id || inside_loop(c);
}
static bool promoted_index_loop(LmdCompiler* c) {
    // mixed-key guards are costly to emit in short, straight-line functions.
    return c->program->satellite_script && inside_loop(c);
}
static bool native_host_values(LmdCompiler* c, unsigned kinds = K_ANY) {
    // primitive receivers cannot carry native object storage, even beside a host import.
    constexpr unsigned primitives = K_UNDEFINED | K_NULL | K_BOOL | K_NUMBER | K_STRING | K_BIGINT | K_SYMBOL;
    if (kinds && !(kinds & ~primitives)) return false;
    LmdFunction* active = c->inlining ? c->inlining->function : c->function;
    return c->program->native_host_values && !c->program->direct_stdio &&
        (!c->program->closed_stdio || active->uses_process);
}
static bool cold_host_operation(LmdCompiler* c) {
    return !repeated_execution(c) && native_host_values(c);
}
static MIR_reg_t global_binding_access(LmdCompiler* c, AstNode* site, bool write,
        MIR_reg_t value = 0, bool allow_missing = false, String* spelling = NULL, bool deleting = false,
        bool presence_only = false) {
    AstNode* target = site->node_type == AST_NODE_ASSIGN ? ((AstAssignNode*)site)->left :
        site->node_type == AST_NODE_UNARY ? ((AstUnaryNode*)site)->operand : site;
    if ((!spelling && (!target || target->node_type != AST_NODE_IDENT)) || !c->program->global_receiver) {
        fail(c, LMD_MVP_REFERENCE, site); return constant(c, ITEM_JS_UNDEFINED);
    }
    MIR_reg_t owner = em_load_at(&c->em, module_slots(c),
        c->program->global_slot * sizeof(Item), MIR_T_I64, "global_binding_object");
    MIR_reg_t name = relocated_constant(c, s2it(spelling ? spelling : ((AstIdentNode*)target)->name));
    LmdBinding* bound = target && target->node_type == AST_NODE_IDENT
        ? identifier_binding(c->program, (AstIdentNode*)target) : NULL;
    // Script function declarations install non-configurable object bindings
    // before execution, so later Scripts cannot shadow them with lexicals.
    // Read the live property: reassignment still changes the invoked callable.
    bool declared_function_read = !write && !deleting && !presence_only && !c->program->satellite_script &&
        bound && bound->reflected_global && bound->entry->scope &&
        (!spelling || spelling == bound->entry->name) && bound->entry->node &&
        bound->entry->node->node_type == AST_NODE_FUNC && !bound->entry->is_annex_b_companion;
    if (c->program->test262_host && c->program->dynamic_source && !declared_function_read) {
        // host Script entries can add global lexicals after this MIR body was compiled.
        auto access = [&](int operation) {
            return em_call_5(&c->em, "mvp_lmd_dynamic_global", MIR_T_I64,
                MIR_T_P, reg(c, c->unit), MIR_T_I64, reg(c, name),
                MIR_T_I64, write ? reg(c, value) : integer(c, ITEM_NULL),
                MIR_T_I64, integer(c, operation), MIR_T_I64, integer(c, c->strict), true);
        };
        if (presence_only) {
            MIR_reg_t found = access(JS_INTERP_HOST_HAS);
            check_error(c, found); return found;
        }
        MIR_reg_t joined = em_new_reg(&c->em, "script_global_binding", MIR_T_I64);
        MIR_label_t done = label(c);
        if (allow_missing && !write && !deleting) {
            MIR_reg_t present = access(JS_INTERP_HOST_HAS);
            check_error(c, present);
            move(c, joined, integer(c, ITEM_JS_UNDEFINED));
            branch(c, MIR_BEQ, done, reg(c, present), integer(c, ITEM_FALSE));
        }
        MIR_reg_t result = access(deleting ? JS_INTERP_HOST_DELETE : write ? JS_INTERP_HOST_SET : JS_INTERP_HOST_GET);
        check_error(c, result); move(c, joined, reg(c, result)); put_label(c, done);
        return joined;
    }
    if (presence_only) {
        MIR_reg_t found = property_access(c, LMD_PROP_HAS, owner, name);
        check_error(c, found); return found;
    }
    // strict writes still resolve presence before the assignment; checked reads share their own lookup.
    if (write && c->strict && !allow_missing) {
        MIR_reg_t found = property_access(c, LMD_PROP_HAS, owner, name);
        check_error(c, found);
        MIR_label_t present = label(c);
        branch(c, MIR_BEQ, present, reg(c, found), integer(c, ITEM_TRUE));
        fail(c, LMD_MVP_REFERENCE, site); put_label(c, present);
    }
    MIR_reg_t result = em_call_4(&c->em, "mvp_lmd_class_property", MIR_T_I64,
        MIR_T_I64, reg(c, owner), MIR_T_I64, reg(c, name),
        MIR_T_I64, write ? reg(c, value) : integer(c, ITEM_NULL),
        MIR_T_I64, integer(c, write ? LMD_PROP_SET | (c->strict ? LMD_PROP_STRICT : 0) :
            allow_missing ? LMD_PROP_GET : LMD_PROP_GET_BINDING), true);
    check_error(c, result);
    return result;
}
static LmdReference with_reference(LmdCompiler* c, LmdBinding* binding, AstNode* site);
static LmdValue with_reference_operation(LmdCompiler* c, LmdReference ref, AstNode* site,
    int operation, LmdValue value = {}, bool allow_missing = false);
static LmdValue read_binding(LmdCompiler* c, LmdBinding* b, AstNode* site, bool borrow_scalar = false) {
    if (site && site->node_type == AST_NODE_IDENT && eval_reference_site(c->program, site))
        return eval_reference_operation(c, eval_reference(c, (AstIdentNode*)site).eval_reference, JS_INTERP_REFERENCE_GET);
    if (b && b->with_lookup) return with_reference_operation(c, with_reference(c, b, site), site, LMD_PROP_GET);
    if (LmdScalarField* slot = inline_slot(c, b)) {
        if (is_boxed(slot->value)) check_tdz(c, b, slot->value.reg, site);
        return read_local_value(c, slot->value, borrow_scalar);
    }
    if (!b) return boxed(c, global_binding_access(c, site, false));
    if (b->reflected_global) {
        MIR_reg_t loaded = global_binding_access(c, site, false, 0, false, b->entry->name);
        LmdValue value = b->fixed_global && !(b->kinds & K_NUMBER) ? boxed(c, loaded) : stable_item(c, loaded);
        if (b->fixed_global) value.kind = b->kinds | K_BOXED;
        return value;
    }
    if (b->intrinsic == I_GLOBAL_THIS)
        return boxed(c, em_load_at(&c->em, module_slots(c), c->program->global_slot * sizeof(Item), MIR_T_I64, "global_this"), K_OBJECT);
    if (b->intrinsic >= I_PERFORMANCE || (c->program->typed_storage && typed_intrinsic(b->intrinsic) >= 0) || ((b->intrinsic == I_ERROR ||
            ((b->intrinsic == I_STRING || b->intrinsic == I_NUMBER) && c->program->primitives) ||
            b->intrinsic == I_OBJECT || b->intrinsic == I_ARRAY || b->intrinsic == I_MAP || b->intrinsic == I_MATH) && c->program->library_active))
        return boxed(c, em_load_at(&c->em, module_slots(c), b->slot * sizeof(Item), MIR_T_I64,
            "host_binding"), b->kinds);
    if (b->intrinsic >= 4) { fail(c, LMD_MVP_CAPABILITY, site); return boxed(c, constant(c, ITEM_JS_UNDEFINED)); }
    if (b->intrinsic) return b->intrinsic == 1
        ? boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED)
        : number(c, b->intrinsic == 2 ? NAN : INFINITY);
    MIR_reg_t source = b->native ? b->reg : binding_item(c, b);
    if (!b->native) check_tdz(c, b, source, site);
    bool floating = b->native && (b->kinds & K_NUMBER) && !b->integer;
    MIR_reg_t copy = em_new_reg(&c->em, "read", floating ? MIR_T_D : MIR_T_I64);
    move(c, copy, reg(c, source), floating);
    if (b->native) {
        for (LmdNumberFacts* facts = c->number_facts; b->number_present && facts; facts = facts->parent)
            for (int i = 0; i < 2; i++) if (facts->bindings[i] == b) {
                LmdValue value = {copy, K_NUMBER, false, 0, b->integer, range(c->program, site, true, true)};
                // keep arithmetic in the binding's lane; index consumers can materialize an integer.
                if (facts->ranges[i].state == 1) value.range = facts->ranges[i];
                return value;
            }
        MIR_reg_t present = 0;
        if (b->number_present) {
            present = em_new_reg(&c->em, "present_snapshot", MIR_T_I64);
            move(c, present, reg(c, b->number_present));
        }
        return {copy, b->kinds, false, 0, b->integer, range(c->program, site, true, present != 0), present};
    }
    // parameter kinds cover every incoming call and assignment, including missing arguments.
    bool known = b->entry->is_parameter || b->dominated || (b->entry->is_const && b->writes == 1) ||
        (b->target && b->target->ast->entry == b->entry &&
        b->entry->node && b->entry->node->node_type == AST_NODE_FUNC && !b->entry->is_annex_b_companion);
    if (known && !(b->kinds & K_NUMBER)) return boxed(c, copy, b->kinds);
    LmdValue result = borrow_scalar || !(b->kinds & K_NUMBER) ? boxed(c, copy) : stable_item(c, copy);
    if (known) result.kind = b->kinds | K_BOXED;
    else if (!(b->kinds & ~(K_NUMBER | K_BOOL | K_STRING | K_NULL | K_UNDEFINED))) {
        // captured scalar writes retain their domain; hoisted var reads still include undefined.
        result.kind = b->kinds | K_BOXED | (b->entry->is_lexical ? 0 : K_UNDEFINED);
    }
    return result;
}
static void write_binding(LmdCompiler* c, LmdBinding* b, LmdValue v, AstNode* site, bool initialize = false) {
    // a later read must observe this write, including undefined and writes in only one branch.
    for (LmdNumberFacts* facts = c->number_facts; facts; facts = facts->parent)
        for (LmdBinding*& known : facts->bindings) if (known == b) known = NULL;
    if (b && b->with_lookup) {
        with_reference_operation(c, with_reference(c, b, site), site, LMD_PROP_SET, v); return;
    }
    if (!b) { global_binding_access(c, site, true, box(c, v).reg); return; }
    if (b->ast_capture) {
        // synthetic dependency declarations own no values; source writes were rejected by admission.
        if (!initialize) mvp_lmd_program_diagnostic(c->program, site, "AST capture is read only");
        return;
    }
    if (b->module_import) { fail(c, LMD_MVP_TYPE, site); return; }
    if (b->reflected_global) {
        global_binding_access(c, site, true, box(c, v).reg, false, b->entry->name); return;
    }
    if (b->intrinsic >= 4) { fail(c, LMD_MVP_CAPABILITY, site); return; }
    if (b->intrinsic) { if (c->strict) fail(c, LMD_MVP_TYPE, site); return; }
    LmdScalarField* local = inline_slot(c, b);
    if (!initialize && (local ? is_boxed(local->value) : !b->native))
        check_tdz(c, b, local ? local->value.reg : binding_item(c, b), site);
    if (!initialize && (b->entry->is_const || b->entry->is_function_name_binding)) {
        if (!b->entry->is_function_name_binding || c->strict) fail(c, LMD_MVP_TYPE, site);
        return;
    }
    if (local) {
        if (c->integer_bail && v.range.lower < 1)
            branch(c, MIR_BEQ, c->integer_bail, reg(c, v.reg), integer(c, 0));
        scalar_field_write(c, local, v); return;
    }
    if (b->native) {
        if (b->number_present) {
            MIR_reg_t present = v.number_present ? v.number_present :
                op(c, MIR_NE, reg(c, tag(c, v)), integer(c, LMD_TYPE_UNDEFINED));
            move(c, b->number_present, reg(c, present));
            move(c, b->reg, reg(c, scalar_reg(c, v, b->kinds, b->integer)), !b->integer);
        } else move(c, b->reg, reg(c, scalar_reg(c, v, b->kinds, b->integer)), b->kinds == K_NUMBER && !b->integer);
    } else {
        v = box(c, v);
        if (b->module_cell) {
            if (c->program->satellite_script &&
                    !c->program->satellite_script->is_module && !b->entry->is_lexical) {
                // the shared setter also synchronizes the caller's registered var/slab mirror.
                // ES-module declarations stay private even when non-lexical.
                MIR_reg_t stored = em_call_3(&c->em, "js_set_global_property_after_with_lookup", MIR_T_I64,
                    MIR_T_I64, relocated(c, s2it(b->entry->name)), MIR_T_I64, reg(c, v.reg),
                    MIR_T_I64, integer(c, c->strict), true);
                check_error(c, stored); return;
            }
            MIR_reg_t state = em_load_at(&c->em, c->unit, offsetof(MvpLmdProgram, module_state), MIR_T_I64, "module_state");
            em_call_void_3(&c->em, "lambda_module_var_store", MIR_T_P, reg(c, state),
                MIR_T_I64, integer(c, b->slot), MIR_T_I64, reg(c, v.reg), false);
            if (c->program->satellite_script && c->program->satellite_script->interp_exports) {
                // the legacy AST namespace mirrors exported aliases outside the slab.
                em_call_void_3(&c->em, "js_interp_publish_export_bindings",
                    MIR_T_P, relocated(c, (uint64_t)c->program->satellite_script),
                    MIR_T_P, relocated(c, (uint64_t)b->satellite_entry),
                    MIR_T_I64, reg(c, v.reg), true);
            }
        } else if (b->captured) {
            MIR_reg_t cell = binding_cell(c, b);
            MIR_reg_t stored = em_call_3(&c->em, "mvp_lmd_array_store", MIR_T_I64, MIR_T_I64,
                reg(c, cell), MIR_T_I64, integer(c, 0), MIR_T_I64, reg(c, v.reg), true);
            check_error(c, stored);
        } else if (!b->owner->id) em_call_void_4(&c->em, "owned_item_slot_store", MIR_T_P, reg(c, module_slots(c)),
            MIR_T_I64, integer(c, c->program->slot_count), MIR_T_I64, integer(c, b->slot),
            MIR_T_I64, reg(c, v.reg), true);
        else if (!(semantic(v) & K_NUMBER)) move(c, b->reg, reg(c, v.reg));
        else {
            if (!b->scalar_home) b->scalar_home = em_scalar_home_new(&c->em);
            MIR_reg_t address = em_materialize_frame_ref(&c->em, em_scalar_home_ref(&c->em, b->scalar_home));
            MIR_reg_t owned = em_adopt_scalar_item_value(&c->em, SCALAR_RETURN_F64, v.reg, address);
            move(c, b->reg, reg(c, owned)); em_scalar_home_bind(&c->em, b->scalar_home, b->reg);
        }
    }
}
static LmdReference with_reference(LmdCompiler* c, LmdBinding* binding, AstNode* site) {
    LmdReference ref = {binding->fallback};
    ref.name = relocated_constant(c, s2it(binding->entry->name));
    ref.with_object = em_new_reg(&c->em, "with_reference_base", MIR_T_I64);
    move(c, ref.with_object, integer(c, ITEM_JS_UNDEFINED)); boxed(c, ref.with_object);
    MIR_label_t done = label(c);
    for (LmdWithLookup* lookup = binding->with_lookup; lookup; lookup = lookup->outer) {
        // the saved object is internal; an eval-aware identifier site would resolve the guest name instead.
        LmdValue object = read_binding(c, lookup->object, lookup->object->entry->node);
        MIR_reg_t found = em_call_4(&c->em, "mvp_lmd_with_binding", MIR_T_I64,
            MIR_T_I64, reg(c, object.reg), MIR_T_I64, reg(c, ref.name),
            MIR_T_I64, integer(c, ITEM_NULL), MIR_T_I64, integer(c, LMD_PROP_HAS), true);
        check_error(c, found);
        MIR_label_t next = label(c);
        branch(c, MIR_BEQ, next, reg(c, found), integer(c, ITEM_FALSE));
        move(c, ref.with_object, reg(c, object.reg)); jump(c, done); put_label(c, next);
    }
    put_label(c, done); return ref;
}
static LmdValue with_reference_operation(LmdCompiler* c, LmdReference ref, AstNode* site,
        int operation, LmdValue value, bool allow_missing) {
    MIR_reg_t result = em_new_reg(&c->em, "with_reference_value", MIR_T_I64);
    MIR_label_t ordinary = label(c), done = label(c);
    branch(c, MIR_BEQ, ordinary, reg(c, ref.with_object), integer(c, ITEM_JS_UNDEFINED));
    MIR_reg_t resolved = em_call_4(&c->em, "mvp_lmd_with_binding", MIR_T_I64,
        MIR_T_I64, reg(c, ref.with_object), MIR_T_I64, reg(c, ref.name),
        MIR_T_I64, operation == LMD_PROP_SET ? reg(c, box(c, value).reg) : integer(c, ITEM_NULL),
        MIR_T_I64, integer(c, operation | (c->strict ? LMD_PROP_STRICT : 0)), true);
    check_error(c, resolved); move(c, result, reg(c, resolved)); jump(c, done);
    put_label(c, ordinary);
    if (operation == LMD_PROP_GET) {
        LmdValue fallback = !ref.binding && allow_missing ?
            boxed(c, global_binding_access(c, site, false, 0, true)) : read_binding(c, ref.binding, site);
        move(c, result, reg(c, box(c, fallback).reg));
    } else if (operation == LMD_PROP_SET) {
        write_binding(c, ref.binding, value, site);
        move(c, result, reg(c, box(c, value).reg));
    } else {
        if (ref.binding && !ref.binding->reflected_global) move(c, result, integer(c, ITEM_FALSE));
        else {
            MIR_reg_t global = em_load_at(&c->em, module_slots(c), c->program->global_slot * sizeof(Item), MIR_T_I64, "with_delete_global");
            MIR_reg_t removed = property_access(c, LMD_PROP_DELETE, global, ref.name);
            check_error(c, removed); move(c, result, reg(c, removed));
        }
    }
    put_label(c, done); return stable_item(c, result);
}
static MIR_reg_t property_key(LmdCompiler* c, LmdValue value, bool typed = false, bool integral_number = false) {
    double maximum = typed ? INT53_MAX : UINT32_MAX - 1.0;
    int64_t invalid = typed ? -3 : -2;
    if (value.literal) return constant(c, value.number >= 0 && value.number <= maximum &&
        value.number == trunc(value.number) ? (uint64_t)value.number : (uint64_t)invalid);
    materialize_integer_operand(c, &value);
    if (value.integer) {
        bool bounded = value.range.state == 1 && value.range.lower >= 0 && value.range.upper <= maximum;
        if (bounded && !value.number_present)
            return value.reg;
        MIR_reg_t index = constant(c, value.number_present ? (uint64_t)-2 : (uint64_t)invalid);
        MIR_label_t done = label(c);
        if (value.number_present) {
            branch_truth(c, done, value.number_present, false);
            move(c, index, MIR_new_int_op(c->em.ctx, invalid));
        }
        if (!bounded) branch(c, MIR_UBGT, done, reg(c, value.reg), integer(c, (uint64_t)maximum));
        move(c, index, reg(c, value.reg)); put_label(c, done); return index;
    }
    unsigned k = semantic(value);
    MIR_reg_t result = em_new_reg(&c->em, "index", MIR_T_I64);
    MIR_label_t numeric = label(c), done = label(c);
    if (c->program->symbols && (k & K_SYMBOL)) {
        move(c, result, integer(c, -2));
        branch(c, MIR_BEQ, done, reg(c, tag(c, value)), integer(c, LMD_TYPE_SYMBOL));
    }
    if (value.number_present) {
        move(c, result, MIR_new_int_op(c->em.ctx, -2));
        branch_truth(c, done, value.number_present, false);
    } else if (k != K_NUMBER) {
        if (k != K_STRING) branch(c, MIR_BEQ, numeric, reg(c, tag(c, value)), integer(c, LMD_TYPE_FLOAT));
        LmdValue string = to_string(c, value);
        move(c, result, reg(c, em_call_2(&c->em, "mvp_lmd_string_key", MIR_T_I64,
            MIR_T_P, reg(c, payload(c, string.reg)), MIR_T_I64, integer(c, typed), true))); jump(c, done);
    }
    put_label(c, numeric);
    MIR_reg_t d = to_number(c, value);
    move(c, result, MIR_new_int_op(c->em.ctx, invalid));
    MIR_reg_t i = integer_lane(c, d, 0, maximum, done, !integral_number);
    move(c, result, reg(c, i)); put_label(c, done); return result;
}
static LmdScalarField* scalar_reference(LmdReference ref) {
    if (!ref.plan || !ref.plan->scalar_binding) return NULL;
    int index = 0;
    FOR_EACH_MAP_FIELD(ref.plan->blueprint, field) {
        if (field == ref.field) return &ref.plan->scalar_fields[index];
        index++;
    }
    return NULL;
}
static LmdValue read_local_value(LmdCompiler* c, LmdValue value, bool borrow_scalar) {
    if (is_boxed(value)) {
        if (borrow_scalar || !(semantic(value) & K_NUMBER)) {
            MIR_reg_t copy = em_new_reg(&c->em, "local_borrow", MIR_T_I64);
            move(c, copy, reg(c, value.reg)); return boxed(c, copy, semantic(value));
        }
        LmdValue copy = stable_item(c, value.reg); copy.kind = value.kind; return copy;
    }
    bool floating = (semantic(value) & K_NUMBER) && !value.integer;
    MIR_reg_t copy = em_new_reg(&c->em, "local_read", floating ? MIR_T_D : MIR_T_I64);
    move(c, copy, reg(c, value.reg), floating); value.reg = copy; value.literal = false;
    if (value.number_present) {
        MIR_reg_t present = em_new_reg(&c->em, "local_present", MIR_T_I64);
        move(c, present, reg(c, value.number_present)); value.number_present = present;
    }
    return value;
}
static void scalar_field_write(LmdCompiler* c, LmdScalarField* field, LmdValue value) {
    if (!field->written) { field->value = is_boxed(value) ? read_local_value(c, value) : value; return; }
    bool native = field->kinds == K_NUMBER || field->kinds == K_BOOL;
    bool floating = field->kinds == K_NUMBER && !field->integer;
    if (!field->value.reg) {
        field->value = {em_new_reg(&c->em, "local_field", floating ? MIR_T_D : MIR_T_I64),
            field->kinds | (native ? 0u : (unsigned)K_BOXED), false, 0, field->integer, field->range};
        if (!native) {
            boxed(c, field->value.reg);
            field->home = em_scalar_home_new(&c->em);
        }
    }
    MIR_reg_t stored;
    if (native) stored = scalar_reg(c, value, field->kinds, field->integer);
    else if (!(semantic(value) & K_NUMBER)) stored = box(c, value).reg;
    else {
        MIR_reg_t address = em_materialize_frame_ref(&c->em, em_scalar_home_ref(&c->em, field->home));
        stored = em_adopt_scalar_item_value(&c->em, SCALAR_RETURN_F64, box(c, value).reg, address);
    }
    move(c, field->value.reg, reg(c, stored), floating);
    if (!native) em_scalar_home_bind(&c->em, field->home, field->value.reg);
}
static LmdObjectPlan* value_plan(LmdCompiler* c, AstNode* node) {
    if (node && node->node_type == AST_NODE_IDENT) {
        if (c->inlining && c->inlining->scalar_receiver && named(((AstIdentNode*)node)->name, "this"))
            return c->inlining->scalar_receiver;
        LmdBinding* b = identifier_binding(c->program, (AstIdentNode*)node);
        for (LmdInlineFrame* frame = c->inlining; frame; frame = frame->parent)
            for (int i = 0; i < frame->count; i++) if (frame->bindings[i] == b) return frame->plans[i];
    }
    return object_plan(c->program, node);
}
static MIR_reg_t planned_shape(LmdCompiler* c, LmdObjectPlan* plan) {
    return em_load_at(&c->em, relocated_constant(c, (uint64_t)plan), offsetof(LmdObjectPlan, shape), MIR_T_I64, "literal_shape");
}
static LmdValue field_read(LmdCompiler* c, LmdReference ref) {
    ShapeEntry* field = ref.field;
    TypeId type = field->type->type_id;
    MIR_reg_t data = em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_MAP_DATA, MIR_T_I64, "field_data");
    if (type == LMD_TYPE_NULL || type == LMD_TYPE_UNDEFINED)
        return boxed(c, constant(c, type == LMD_TYPE_NULL ? ITEM_NULL : ITEM_JS_UNDEFINED));
    // Packed bool predecessors can leave a word lane unaligned for MIR's target matcher.
    if (type != LMD_TYPE_BOOL && field->byte_offset % sizeof(uint64_t))
        return boxed(c, em_call_2(&c->em, "map_shape_field_to_item", MIR_T_I64,
            MIR_T_P, reg(c, data), MIR_T_P, relocated(c, (uint64_t)field), true));
    MIR_reg_t value = em_load_at(&c->em, data, field->byte_offset,
        type == LMD_TYPE_FLOAT ? MIR_T_D : type == LMD_TYPE_BOOL ? MIR_T_U8 : MIR_T_I64, "field_value");
    if (type == LMD_TYPE_INT) return {value, K_NUMBER, false, 0, true};
    if (type == LMD_TYPE_FLOAT) return {value, K_NUMBER};
    if (type == LMD_TYPE_BOOL) return {value, K_BOOL};
    if (type == LMD_TYPE_STRING)
        value = op(c, MIR_OR, reg(c, value), integer(c, (uint64_t)type << 56));
    return boxed(c, value);
}
static bool field_write(LmdCompiler* c, LmdReference ref, LmdValue value, MIR_label_t miss,
        bool fresh = false, bool* shape_preserved = NULL) {
    TypeId type = ref.field->type->type_id;
    if (type != LMD_TYPE_BOOL && type != LMD_TYPE_NULL && type != LMD_TYPE_UNDEFINED &&
            ref.field->byte_offset % sizeof(uint64_t)) return false;
    unsigned k = semantic(value);
    bool matches = type == LMD_TYPE_INT || type == LMD_TYPE_FLOAT ? k == K_NUMBER :
        type == LMD_TYPE_BOOL ? k == K_BOOL : type == LMD_TYPE_NULL ? k == K_NULL :
        type == LMD_TYPE_UNDEFINED ? k == K_UNDEFINED : type == LMD_TYPE_STRING ? k == K_STRING :
        type == LMD_TYPE_FUNC ? k == K_FUNCTION : type == LMD_TYPE_ARRAY ? k == K_ARRAY :
        type == LMD_TYPE_MAP ? k == K_OBJECT || k == K_MAP : false;
    bool optional_object = type == LMD_TYPE_MAP && (k & K_OBJECT) && !(k & ~(K_OBJECT | K_NULL | K_UNDEFINED));
    // only an unconditional typed store preserves a fresh literal's shape on every path.
    if (shape_preserved) *shape_preserved = matches &&
        (type != LMD_TYPE_INT || value.integer) && type != LMD_TYPE_FLOAT;
    if (!matches && !optional_object) return false;
    if (!matches) branch(c, MIR_BNE, miss, reg(c, tag(c, value)), integer(c, LMD_TYPE_MAP));
    // this guard runs after the RHS: calls and computed keys may have reshaped the owner.
    if (!fresh) em_guard_map_shape(&c->em, ref.owner.reg, planned_shape(c, ref.plan), miss,
        semantic(ref.owner) == K_OBJECT || semantic(ref.owner) == K_MAP);
    MIR_reg_t data = em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_MAP_DATA, MIR_T_I64, "field_data");
    // an unboxed double already proves the float lane; only boxed values need a physical-tag check.
    if (!value.integer && (type == LMD_TYPE_INT || (type == LMD_TYPE_FLOAT && is_boxed(value)))) {
        MIR_reg_t raw = op(c, MIR_URSH, reg(c, box(c, value).reg), integer(c, 56));
        branch(c, type == LMD_TYPE_INT ? MIR_BNE : MIR_BEQ, miss, reg(c, raw), integer(c, LMD_TYPE_INT));
    } else if (type == LMD_TYPE_FLOAT && value.integer) jump(c, miss);
    MIR_reg_t stored = type == LMD_TYPE_INT ? (value.integer ? value.reg : em_unbox_finite_int_item(&c->em, box(c, value).reg)) : type == LMD_TYPE_FLOAT ? to_number(c, value) :
        type == LMD_TYPE_BOOL ? truth(c, value) : type == LMD_TYPE_NULL || type == LMD_TYPE_UNDEFINED ? constant(c, 0) :
        type == LMD_TYPE_STRING || type == LMD_TYPE_FUNC ? payload(c, box(c, value).reg) : box(c, value).reg;
    em_store_at(&c->em, data, ref.field->byte_offset,
        type == LMD_TYPE_FLOAT ? MIR_T_D : type == LMD_TYPE_BOOL || type == LMD_TYPE_UNDEFINED ? MIR_T_U8 : MIR_T_I64, stored);
    return true;
}
// D7.4.1: shared shape lookup produces invocation-local metadata, never site feedback.
static MIR_reg_t own_data_field(LmdCompiler* c, MIR_reg_t owner, MIR_reg_t name,
        MIR_label_t miss, MIR_reg_t shape = 0, const LmdShapeSet* predicted = NULL, String* spelling = NULL) {
    if (!shape) {
        em_guard_container(&c->em, owner, LMD_TYPE_MAP, miss);
        branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, owner,
            LAMBDA_GC_OFF_CONTAINER_MAP_KIND, MIR_T_U8, "own_map_kind")), integer(c, MAP_KIND_PLAIN));
        shape = em_load_at(&c->em, owner, LAMBDA_GC_OFF_MAP_TYPE, MIR_T_I64, "own_shape");
    }
    MIR_reg_t field = 0;
    MIR_label_t found = NULL;
    if (predicted && spelling) for (int i = 0; i < predicted->count; i++) {
        LmdObjectPlan* plan = predicted->plans[i];
        ShapeEntry* entry = typemap_hash_lookup(plan->blueprint, spelling->chars, spelling->len);
        if (!entry || entry->byte_offset < 0 || (entry->flags & JSPD_IS_ACCESSOR)) continue;
        if (!field) { field = em_new_reg(&c->em, "own_field", MIR_T_I64); found = label(c); }
        MIR_label_t next = label(c);
        // Lambda's inferred-shape route: compare a source recipe, never an execution-learned cell.
        branch(c, MIR_BNE, next, reg(c, shape), reg(c, planned_shape(c, plan)));
        move(c, field, relocated(c, (uint64_t)entry)); jump(c, found); put_label(c, next);
    }
    // foreign declared layouts retain the adapter's ownership and import rules.
    branch(c, MIR_BEQ, miss, reg(c, shape), integer(c, 0));
    // the carrier and shape are already proven; check the same owner directly without reclassification.
    guard_property_nominal(c, shape, miss, true);
    MIR_reg_t resolved = em_call_2(&c->em, "typemap_hash_lookup_key", MIR_T_P,
        MIR_T_P, reg(c, shape), MIR_T_P, reg(c, payload(c, name)), true);
    if (field) { move(c, field, reg(c, resolved)); put_label(c, found); }
    else field = resolved;
    branch_truth(c, miss, field, false);
    branch_truth(c, miss, op(c, MIR_AND, reg(c, em_load_at(&c->em, field,
        offsetof(ShapeEntry, flags), MIR_T_U8, "own_flags")), integer(c, JSPD_IS_ACCESSOR)));
    branch(c, MIR_BLT, miss, reg(c, em_load_at(&c->em, field,
        offsetof(ShapeEntry, byte_offset), MIR_T_I64, "own_offset")), integer(c, 0));
    return field;
}
static MIR_reg_t field_storage(LmdCompiler* c, MIR_reg_t field, MIR_label_t miss) {
    // D3.4.6: Lambda's canonical descriptor owns physical storage, including optional lanes.
    MIR_reg_t descriptor = em_call_1(&c->em, "shape_entry_storage", MIR_T_P,
        MIR_T_P, reg(c, field), true);
    branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, descriptor,
        offsetof(LaneStorageDesc, nullable), MIR_T_U8, "field_nullable")), integer(c, 0));
    return descriptor;
}
static void guard_field_domain(LmdCompiler* c, MIR_reg_t descriptor, TypeId domain, MIR_label_t miss) {
    // D3.4.6: undefined also uses LANE_STORAGE_BOOL. Only the domain proves a boolean.
    branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, descriptor,
        offsetof(LaneStorageDesc, value_domain), MIR_T_U8, "field_domain")), integer(c, domain));
}
static MIR_reg_t native_number_field(LmdCompiler* c, MIR_reg_t data, MIR_reg_t field,
        MIR_reg_t descriptor, MIR_label_t miss) {
    MIR_reg_t storage = em_load_at(&c->em, descriptor, offsetof(LaneStorageDesc, kind), MIR_T_U8, "number_storage");
    MIR_reg_t offset = em_load_at(&c->em, field, offsetof(ShapeEntry, byte_offset), MIR_T_I64, "number_offset");
    MIR_reg_t slot = op(c, MIR_ADD, reg(c, data), reg(c, offset));
    MIR_label_t integral = label(c), done = label(c);
    MIR_reg_t value = em_new_reg(&c->em, "field_number", MIR_T_D);
    branch(c, MIR_BEQ, integral, reg(c, storage), integer(c, LANE_STORAGE_INT));
    branch(c, MIR_BNE, miss, reg(c, storage), integer(c, LANE_STORAGE_FLOAT64));
    move(c, value, reg(c, em_load_at(&c->em, slot, 0, MIR_T_D, "field_float")), true);
    jump(c, done); put_label(c, integral);
    MIR_reg_t lane = em_load_at(&c->em, slot, 0, MIR_T_I64, "field_int");
    em_branch_int53_outside(&c->em, lane, miss);
    move(c, value, reg(c, to_number(c, {lane, K_NUMBER, false, 0, true})), true);
    put_label(c, done); return value;
}
static MIR_reg_t property_access(LmdCompiler* c, int operation, MIR_reg_t owner,
        MIR_reg_t name, MIR_reg_t value, String* spelling, bool numeric,
        const LmdValue* native_value, bool plain, unsigned owner_kind, bool computed_own) {
    if (plain && (operation == LMD_PROP_CREATE_DATA || (!c->program->receiver_abi &&
            (operation == LMD_PROP_SET || operation == LMD_PROP_DELETE)))) {
        // literal CreateDataProperty targets are fresh and unexposed, with default own descriptors.
        // Lambda owns their shape transitions and scalar homes, even in reflective units.
        // closed units without Symbol exposure produce only canonical ordinary string keys.
        bool text_key = !c->program->symbols;
        MIR_reg_t key = payload(c, name);
        MIR_reg_t stored = operation != LMD_PROP_DELETE
            ? em_call_3(&c->em, text_key ? "map_shape_set_text" : "map_shape_set", MIR_T_I64, MIR_T_P, reg(c, owner),
                MIR_T_P, reg(c, key), MIR_T_I64, reg(c, value), true)
            : em_call_2(&c->em, text_key ? "map_shape_delete_text" : "map_shape_delete", MIR_T_I64,
                MIR_T_P, reg(c, owner), MIR_T_P, reg(c, key), true);
        // C bool returns use only the low byte, as in the shared field-store path.
        MIR_label_t done = label(c);
        branch_truth(c, done, op(c, MIR_AND, reg(c, stored), integer(c, UINT8_MAX)));
        fail(c, LMD_MVP_MEMORY, NULL); put_label(c, done);
        return operation == LMD_PROP_DELETE ? constant(c, ITEM_TRUE) : value;
    }
    if (c->program->receiver_abi) {
        LmdFunction* active = c->inlining ? c->inlining->function : c->function;
        bool initializing = !c->program->property_callbacks && operation == LMD_PROP_SET && active->home &&
            active->id == active->home->constructor_id;
        // array/string length heads already cover the common path; keep their open miss compact.
        bool sequence_length = named(spelling, "length") && (owner_kind & (K_ARRAY | K_STRING));
        // computed keys on known object carriers share the guarded own-data lookup; misses retain full semantics.
        bool own_key = spelling ?
            !(spelling->len && spelling->chars[0] >= '0' && spelling->chars[0] <= '9') :
            computed_own && (owner_kind == K_OBJECT || owner_kind == K_MAP);
        bool own_read = operation == LMD_PROP_GET && (owner_kind & (K_OBJECT | K_MAP)) &&
            !sequence_length && repeated_execution(c) && !compact_property_dispatch(c) &&
            own_key;
        MIR_reg_t joined = 0;
        MIR_label_t done = NULL, semantic_read = own_read ? label(c) : NULL;
        auto load_field = [&](MIR_reg_t data, MIR_reg_t field) {
            // Lambda owns packed/optional decoding; lazy globals retain semantic lookup.
            MIR_reg_t loaded = em_call_2(&c->em, "map_shape_field_to_item", MIR_T_I64,
                MIR_T_P, reg(c, data), MIR_T_P, reg(c, field), true);
            if (own_read) branch(c, MIR_BEQ, semantic_read, reg(c, loaded), integer(c, ITEM_JS_LAZY_GLOBAL_SENTINEL));
            if (numeric) { check_error(c, loaded); loaded = to_number(c, boxed(c, loaded)); }
            return loaded;
        };
        if (own_read) {
            // this shared own lookup is independent of execution-populated cache state.
            if (!done) {
                done = label(c);
                joined = em_new_reg(&c->em, "own_property", numeric ? MIR_T_D : MIR_T_I64);
            }
            MIR_label_t missing = label(c);
            MIR_reg_t field = own_data_field(c, owner, name, missing);
            // the existing shared decoder also owns optional layouts and numeric consumption.
            MIR_reg_t data = em_load_at(&c->em, owner, LAMBDA_GC_OFF_MAP_DATA, MIR_T_I64, "own_data");
            if (numeric) {
                MIR_label_t decode = label(c);
                MIR_reg_t descriptor = field_storage(c, field, decode);
                move(c, joined, reg(c, native_number_field(c, data, field, descriptor, decode)), true);
                jump(c, done); put_label(c, decode);
            }
            move(c, joined, reg(c, load_field(data, field)), numeric); jump(c, done);
            put_label(c, missing); put_label(c, semantic_read);
        }
        if (native_value && (owner_kind & (K_OBJECT | K_MAP)) && spelling &&
                repeated_execution(c) && !compact_property_dispatch(c) &&
                !(spelling->len && spelling->chars[0] >= '0' && spelling->chars[0] <= '9')) {
            // the evaluated RHS can use an existing writable lane without boxing or a shape transition.
            done = label(c); joined = constant(c, ITEM_JS_UNDEFINED);
            MIR_label_t miss = label(c);
            MIR_reg_t field = own_data_field(c, owner, name, miss);
            branch_truth(c, miss, op(c, MIR_AND, reg(c, em_load_at(&c->em, field,
                offsetof(ShapeEntry, flags), MIR_T_U8, "own_writable")), integer(c, JSPD_NON_WRITABLE)));
            MIR_reg_t descriptor = field_storage(c, field, miss);
            LaneStorageKind lane = semantic(*native_value) == K_BOOL ? LANE_STORAGE_BOOL :
                native_value->integer ? LANE_STORAGE_INT : LANE_STORAGE_FLOAT64;
            if (lane == LANE_STORAGE_BOOL) guard_field_domain(c, descriptor, LMD_TYPE_BOOL, miss);
            else branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, descriptor,
                offsetof(LaneStorageDesc, kind), MIR_T_U8, "own_storage")), integer(c, lane));
            MIR_reg_t data = em_load_at(&c->em, owner, LAMBDA_GC_OFF_MAP_DATA, MIR_T_I64, "own_data");
            MIR_reg_t slot = op(c, MIR_ADD, reg(c, data), reg(c, em_load_at(&c->em, field,
                offsetof(ShapeEntry, byte_offset), MIR_T_I64, "own_offset")));
            em_store_at(&c->em, slot, 0, lane == LANE_STORAGE_FLOAT64 ? MIR_T_D :
                lane == LANE_STORAGE_BOOL ? MIR_T_U8 : MIR_T_I64, native_value->reg);
            jump(c, done); put_label(c, miss);
        }
        if (native_value) value = box(c, *native_value).reg;
        MIR_reg_t result = em_call_4(&c->em, c->program->property_callbacks ?
            "mvp_lmd_class_property" : native_host_values(c, owner_kind) ?
            "mvp_lmd_class_property_host" : "mvp_lmd_class_property_fixed", MIR_T_I64,
            MIR_T_I64, reg(c, owner), MIR_T_I64, name ? reg(c, name) : integer(c, ITEM_JS_UNDEFINED),
            MIR_T_I64, value ? reg(c, value) : integer(c, ITEM_JS_UNDEFINED),
            MIR_T_I64, integer(c, initializing ? LMD_PROP_INITIALIZE : operation |
                (c->strict && (operation == LMD_PROP_SET || operation == LMD_PROP_DELETE) ? LMD_PROP_STRICT : 0)), true);
        if (numeric) { check_error(c, result); result = to_number(c, boxed(c, result)); }
        if (!done) return result;
        move(c, joined, reg(c, result), numeric); put_label(c, done); return joined;
    }
    if (operation >= LMD_PROP_KEYS)
        return em_call_2(&c->em, c->program->property_callbacks ?
            "mvp_lmd_object_project" : "mvp_lmd_object_project_fixed", MIR_T_I64,
            MIR_T_I64, reg(c, owner), MIR_T_I64, integer(c, operation - LMD_PROP_KEYS), true);
    if (operation == LMD_PROP_DELETE)
        return em_call_2(&c->em, "mvp_lmd_property_delete", MIR_T_I64,
            MIR_T_I64, reg(c, owner), MIR_T_I64, reg(c, name), true);
    const char* helper = operation == LMD_PROP_SET ? "mvp_lmd_property_set" :
        operation >= LMD_PROP_OWN ? "mvp_lmd_property_has" : "mvp_lmd_property_get";
    if (!c->program->property_callbacks) {
        if (operation == LMD_PROP_SET) helper = "mvp_lmd_property_set_fixed";
        else if (operation < LMD_PROP_OWN) helper = "mvp_lmd_property_get_fixed";
    }
    return em_call_3(&c->em, helper, MIR_T_I64, MIR_T_I64, reg(c, owner), MIR_T_I64, reg(c, name),
        MIR_T_I64, operation == LMD_PROP_SET ? reg(c, value) :
            integer(c, operation == LMD_PROP_CALLEE || operation == LMD_PROP_HAS), true);
}
static LmdValue canonical_key(LmdCompiler* c, LmdValue value, bool preserve_number = false) {
    MIR_reg_t result = 0;
    MIR_label_t done = NULL;
    if (preserve_number && (semantic(value) & K_NUMBER)) {
        if (semantic(value) == K_NUMBER) return value;
        result = em_new_reg(&c->em, "index_key", MIR_T_I64);
        move(c, result, reg(c, box(c, value).reg));
        done = label(c);
        // numeric indices need no allocating spelling; other keys convert once before the RHS.
        branch(c, MIR_BEQ, done, reg(c, tag(c, value)), integer(c, LMD_TYPE_FLOAT));
    }
    // primitive keys cannot produce Symbols through reentry; keep native Numbers out of scalar homes.
    constexpr unsigned string_primitives = K_UNDEFINED | K_NULL | K_BOOL | K_NUMBER | K_STRING | K_BIGINT;
    unsigned kinds = semantic(value);
    bool primitive = kinds && !(kinds & ~string_primitives);
    LmdValue string = c->program->symbols && !primitive ? box(c, value) : to_string(c, value);
    MIR_reg_t key = em_call_1(&c->em, c->program->coercion_callbacks ?
        "mvp_lmd_property_key" : "mvp_lmd_property_key_fixed", MIR_T_I64, MIR_T_I64, reg(c, string.reg), true);
    check_error(c, key);
    if (!done) return boxed(c, key, K_STRING);
    move(c, result, reg(c, key)); put_label(c, done);
    return boxed(c, result, K_NUMBER | K_STRING);
}
static MIR_reg_t reference_name(LmdCompiler* c, LmdReference ref) {
    return ref.name ? ref.name : canonical_key(c, ref.deferred_name).reg;
}
static bool compact_mixed_read(LmdCompiler* c, unsigned kinds) {
    return c->program->library_active && c->program->receiver_abi &&
        (!kinds || (kinds & (kinds - 1))) && (c->program->primitives || cold_host_operation(c)) &&
        (!repeated_execution(c) || compact_property_dispatch(c));
}
static LmdReference reference(LmdCompiler* c, AstNode* n, bool capture_name = false, bool defer_key = false,
        bool read_only = false) {
    if (n->node_type == AST_NODE_CALL_EXPR) {
        // Annex B admits sloppy call targets but throws after the call, before RHS or numeric conversion.
        expression(c, n); fail(c, LMD_MVP_REFERENCE, n);
        LmdReference result = {}; result.invalid_target = true; return result;
    }
    if (n->node_type == AST_NODE_IDENT) {
        if (eval_reference_site(c->program, n)) return eval_reference(c, (AstIdentNode*)n);
        LmdBinding* binding = identifier_binding(c->program, (AstIdentNode*)n);
        LmdReference ref = binding && binding->with_lookup ? with_reference(c, binding, n) : LmdReference{binding};
        if (!binding && c->strict && c->program->global_receiver)
            ref.global_presence = global_binding_access(c, n, false, 0, false, NULL, false, true);
        return ref;
    }
    AstFieldNode* field = (AstFieldNode*)n;
    LmdObjectPlan* local = value_plan(c, field->object);
    if (local && local->scalar_binding) {
        String* name = ((AstIdentNode*)field->property)->name;
        ShapeEntry* entry = typemap_hash_lookup(local->blueprint, name->chars, name->len);
        return {NULL, {}, 1, true, 0, 0, local, entry};
    }
    bool continues = field->source_span.start_byte == field->object->source_span.start_byte;
    LmdValue owner = box(c, expression(c, field->object, false, false, continues));
    bool guarded_dense = false;
    if (field->object->node_type == AST_NODE_IDENT) {
        LmdBinding* binding = identifier_binding(c->program, (AstIdentNode*)field->object);
        for (int i = 0; i < c->dense_array_count; i++)
            if (c->dense_arrays[i] == binding) guarded_dense = true;
    }
    if (guarded_dense) owner.kind = K_BOXED | K_ARRAY;
    if (field->optional) {
        branch(c, MIR_BEQ, c->optional_exit, reg(c, owner.reg), integer(c, ITEM_NULL));
        branch(c, MIR_BEQ, c->optional_exit, reg(c, owner.reg), integer(c, ITEM_JS_UNDEFINED));
    }
    if (!field->computed && field->property->node_type == AST_NODE_IDENT &&
            ((AstIdentNode*)field->property)->name->chars[0] == '#') {
        LmdBinding* binding = identifier_binding(c->program, (AstIdentNode*)field->property);
        if (binding && binding->private_name) {
            LmdReference ref = {NULL, owner};
            ref.name = binding_item(c, binding); ref.private_element = true;
            return ref;
        }
    }
    // lexical property names are canonical pooled names; only computed keys need runtime conversion.
    LmdValue key = field->computed ? expression(c, field->property) : boxed(c, relocated_constant(c, s2it(
        name_pool_create_string(c->program->frontend->name_pool, ((AstIdentNode*)field->property)->name))), K_STRING);
    // primitive keys have no coercion effects; retain their existing index/field plans.
    bool defer_conversion = defer_key && field->computed &&
        (semantic(key) & (K_OBJECT | K_ARRAY | K_MAP | K_TYPED_ARRAY | K_FUNCTION));
    if (field->object->node_type == AST_NODE_IDENT && named(((AstIdentNode*)field->object)->name, "super")) {
        LmdReference ref = {NULL, owner};
        if (defer_conversion) { ref.deferred_name = box(c, key); ref.uncoerced_name = true; }
        else ref.name = field->computed ? canonical_key(c, key).reg : key.reg;
        ref.receiver = c->receiver_cell ? em_load_at(&c->em,
            em_array_element_address(&c->em, c->receiver_cell, constant(c, 0), 8), 0, MIR_T_I64, "super_receiver") : c->receiver;
        root_value(c, ref.receiver, JIT_VALUE_BOXED_ITEM);
        return ref;
    }
    if (defer_conversion) {
        LmdReference ref = {NULL, owner, constant(c, -2)};
        ref.deferred_name = box(c, key); ref.uncoerced_name = true; return ref;
    }
    if (field->computed && (semantic(owner) & (K_NULL | K_UNDEFINED)) &&
            (semantic(key) & (K_OBJECT | K_ARRAY | K_MAP | K_TYPED_ARRAY | K_FUNCTION))) {
        // GetValue rejects a nullish base before effectful ToPropertyKey;
        // simple assignment keeps its existing deferred PutValue path above.
        MIR_label_t valid = label(c);
        branch_truth(c, valid, nullish(c, owner), false);
        fail(c, LMD_MVP_TYPE, n); put_label(c, valid);
    }
    LmdValue name = {};
    bool typed = semantic(owner) == K_TYPED_ARRAY;
    bool known = !field->computed || field->property->node_type == AST_NODE_LITERAL;
    int64_t index = -2;
    if (!field->computed) index = mvp_lmd_string_key(((AstIdentNode*)field->property)->name, typed);
    else if (known) {
        AstLiteralNode* literal = (AstLiteralNode*)field->property;
        if (literal->literal_type == AST_LITERAL_STRING) index = mvp_lmd_string_key(literal->value.string_value, typed);
        else if (literal->literal_type == AST_LITERAL_NUMBER) {
            double d = literal->value.number_value;
            index = d >= 0 && d <= (typed ? INT53_MAX : UINT32_MAX - 1.0) && d == trunc(d)
                ? (int64_t)d : typed ? -3 : -2;
        }
    }
    if (read_only && !known && compact_mixed_read(c, semantic(owner)) && compact_property_dispatch(c)) {
        // the shared reader handles both indices and names. Convert once after the nullish check,
        // without emitting a numeric index and duplicating ToPropertyKey for each receiver arm.
        MIR_reg_t name = canonical_key(c, key).reg;
        return {NULL, owner, constant(c, -2), false, 0, name};
    }
    bool integral_key = false;
    if (!known && !key.integer && !c->inlining && semantic(owner) != K_OBJECT && semantic(owner) != K_MAP &&
            field->property->node_type == AST_NODE_IDENT) {
        LmdBinding* binding = identifier_binding(c->program, (AstIdentNode*)field->property);
        if (binding) {
            if (!binding->integral_indices) {
                double lower;
                binding->integral_indices = integer_binding_writes(c->program, binding, false, &lower) ? 2 : 1;
            }
            integral_key = binding->integral_indices == 2;
        }
    }
    if (typed || semantic(owner) == K_ARRAY || semantic(owner) == K_STRING) {
        if (field->computed && semantic(owner) == K_ARRAY && c->program->property_callbacks) {
            // coerce effectful keys once; numeric indices need a spelling only on a named miss.
            key = canonical_key(c, key, true);
        }
        // optional numeric lanes already carry presence and range proofs; preserve their native index path.
        if (!known && !capture_name && !key.number_present && semantic(key) != K_NUMBER && (semantic(key) & K_NUMBER))
            key = canonical_key(c, key, true);
        LmdReference ref = {NULL, owner, known ? constant(c, (uint64_t)index) : property_key(c, key, typed, integral_key), known, index};
        AstNode* source = field->object;
        if (source->node_type == AST_NODE_IDENT) {
            LmdBinding* b = identifier_binding(c->program, (AstIdentNode*)source);
            source = b && b->entry->is_const && b->writes == 1 ? b->initializer : NULL;
        }
        // evaluating the owner above retains TDZ and source effects before using immutable literal facts.
        if (source && source->node_type == AST_NODE_LITERAL &&
                ((AstLiteralNode*)source)->literal_type == AST_LITERAL_STRING)
            ref.string_literal = ((AstLiteralNode*)source)->value.string_value;
        ref.spelling = member_spelling(field);
        LmdArrayFacts facts = array_facts(c->program, field->object);
        ref.lanes = facts.lanes;
        ref.elements = facts.elements;
        ref.numeric_key = semantic(key) == K_NUMBER || key.number_present;
        ref.key_present = key.number_present;
        LmdBinding* array_binding = field->object->node_type == AST_NODE_IDENT ?
            identifier_binding(c->program, (AstIdentNode*)field->object) : NULL;
        ref.dense_storage = guarded_dense || (array_binding && array_binding->dense_array_storage);
        // a present integer element retains its range even when the producer can be absent.
        LmdRange bounds = known ? finite_range(index, index) : range(c->program, field->property, true);
        if (!known && key.integer && key.range.state == 1) {
            // inline/payload facts and the read site's guard are independent proofs; retain both.
            if (bounds.state != 1) bounds = key.range;
            else {
                double lower = fmax(bounds.lower, key.range.lower), upper = fmin(bounds.upper, key.range.upper);
                if (lower <= upper) bounds = finite_range(lower, upper);
            }
        }
        ref.in_bounds = !key.number_present && !(facts.lanes & LMD_ARRAY_UNKNOWN) && bounds.state == 1 && facts.length.state == 1 && bounds.lower >= 0 && bounds.upper < facts.length.lower;
        if (guarded_dense && field->computed) {
            // invalid numeric indices join the bounds replay, before any named-property lookup.
            ref.numeric_key = true;
            return ref;
        }
        // numeric nonindices are absent when the unit cannot write named array properties.
        bool index_only = ref.numeric_key && ((!c->program->property_callbacks && !c->program->array_named_properties) ||
            (!key.number_present && bounds.state == 1 && bounds.lower >= 0 && bounds.upper < UINT32_MAX));
        bool fixed_method = ref.spelling && mvp_lmd_builtin_method(ref.spelling,
            semantic(owner) == K_STRING ? LMD_TYPE_STRING : LMD_TYPE_ARRAY);
        if (capture_name && !c->program->symbols && (typed || semantic(owner) == K_STRING ||
                (fixed_method && !c->program->array_method_overrides))) {
            // immutable builtins need a spelling, not an allocating property-key guard.
            ref.name = to_string(c, key).reg;
        } else if (capture_name || ((semantic(owner) == K_ARRAY || c->program->iterators ||
                (semantic(owner) == K_STRING && c->program->primitives)) && !index_only && (!known || index < -1))) {
            // named string misses need their key even when inlining proves a string receiver.
            if (!capture_name && (semantic(key) & K_NUMBER)) ref.deferred_name = key;
            else ref.name = field->computed ? canonical_key(c, key).reg : key.reg;
        }
        // a nonnumeric raw typed key needs its original value only on the named-property branch.
        if (typed && !ref.name && !ref.deferred_name.reg &&
                (ref.key_known ? ref.index == -2 : !ref.numeric_key || ref.key_present))
            ref.deferred_name = key;
        return ref;
    }
    // primitive numeric conversion has no user effects; defer it until an object needs a name.
    if (field->computed && (semantic(key) & K_NUMBER) && !capture_name &&
            ((semantic(owner) != K_OBJECT && semantic(owner) != K_MAP) ||
             (c->program->loop_inputs.views && promoted_index_loop(c)))) {
        bool numeric = semantic(key) == K_NUMBER;
        if (!numeric) key = canonical_key(c, key, true);
        LmdReference ref = {NULL, owner, known ? constant(c, (uint64_t)index) : property_key(c, key, false, integral_key), known, index};
        ref.numeric_key = numeric; ref.deferred_name = key;
        return ref;
    }
    if (!field->computed) {
        name = key;
    } else name = canonical_key(c, key);
    MIR_reg_t slot = known ? constant(c, (uint64_t)index) : property_key(c, name);
    LmdObjectPlan* plan = known ? value_plan(c, field->object) : NULL;
    ShapeEntry* entry = NULL;
    String* spelling = member_spelling(field);
    if (plan && spelling) entry = typemap_hash_lookup(plan->blueprint, spelling->chars, spelling->len);
    bool guarded = false;
    if (field->object->node_type == AST_NODE_IDENT) {
        LmdBinding* b = identifier_binding(c->program, (AstIdentNode*)field->object);
        for (LmdInlineFrame* frame = c->inlining; frame; frame = frame->parent)
            for (int i = 0; i < frame->count; i++) if (frame->bindings[i] == b) guarded |= frame->guarded[i];
    }
    return {NULL, owner, slot, known, index, name.reg, plan, entry,
        spelling ? mvp_lmd_builtin_method(spelling) : 0, known ? object_shapes(c->program, field->object) : LmdShapeSet{}, spelling, guarded};
}
static void array_key_check(LmdCompiler* c, LmdReference ref, AstNode* site) {
    if (ref.key_known) { if (ref.index < -1) fail(c, LMD_MVP_CAPABILITY, site); }
    else {
        MIR_label_t valid = label(c);
        branch(c, MIR_BGE, valid, reg(c, ref.key), MIR_new_int_op(c->em.ctx, -1));
        fail(c, LMD_MVP_CAPABILITY, site); put_label(c, valid);
    }
}
static void property_failure(LmdCompiler* c, LmdValue owner, AstNode* site) {
    MIR_label_t type = label(c);
    branch_truth(c, type, nullish(c, owner));
    fail(c, LMD_MVP_CAPABILITY, site); put_label(c, type);
    fail(c, LMD_MVP_TYPE, site);
}
static void branch_sparse_array(LmdCompiler* c, MIR_label_t fallback, MIR_reg_t owner) {
    if (c->program->excludes_sparse_arrays) return;
    static_assert(JS_ELEMENTS_SPARSE_TAGGED == 0x80 && JS_ELEMENTS_HOLEY_TAGGED < 0x80 &&
        JS_ELEMENTS_PACKED_TAGGED < 0x80 && JS_ELEMENTS_PACKED_NUMERIC < 0x80 && JS_ELEMENTS_NONE < 0x80,
        "the sparse guard uses the existing element-kind sign bit");
    MIR_reg_t kind = em_load_at(&c->em, owner, offsetof(Container, array_flags), MIR_T_I8, "elements_kind");
    // dense states and layout bits are nonnegative; sparse or future high states use fallback.
    branch(c, MIR_BLT, fallback, reg(c, kind), integer(c, 0));
}
static LmdValue array_read(LmdCompiler* c, LmdReference ref, bool borrow_scalar = false,
        bool numeric = false, bool dense = false) {
    MIR_label_t replay = ref.dense_storage && c->dense_loop ? c->dense_loop->bail : NULL;
    bool callbacks = c->program->property_callbacks && !dense && !replay;
    MIR_reg_t size = em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "array_length");
    if (ref.key_known && ref.index == -1) {
        return {size, K_NUMBER, false, 0, true, finite_range(0, UINT32_MAX)};
    }
    // callbacks can replace numeric contents or change length; retain only the current physical proof.
    if (callbacks || replay) { ref.lanes = LMD_ARRAY_UNKNOWN; ref.in_bounds = false; }
    // numeric consumers can merge absence as NaN at the load, without a second conversion branch.
    bool integral = ref.lanes == LMD_ARRAY_ITEMS && ref.elements.state == 1 && (!numeric || ref.in_bounds);
    bool optional = ref.lanes == LMD_ARRAY_ITEMS && (!numeric || integral) && !ref.in_bounds;
    bool known_numbers = ref.lanes == LMD_ARRAY_ITEMS;
    // a numeric consumer can decode an unknown Item here, before it needs a scalar home.
    numeric |= known_numbers;
    bool floating = numeric && !integral;
    MIR_reg_t present = optional ? constant(c, 0) : 0;
    MIR_label_t length = ref.key_known || ref.numeric_key ? NULL : label(c), done = label(c);
    MIR_reg_t result = em_new_reg(&c->em, "element", floating ? MIR_T_D : MIR_T_I64);
    if (length) branch(c, MIR_BEQ, length, reg(c, ref.key), MIR_new_int_op(c->em.ctx, -1));
    move(c, result, floating ? MIR_new_double_op(c->em.ctx, NAN) : integer(c, integral ? 0 : ITEM_JS_UNDEFINED), floating);
    // sparse storage requires holes; closed hole-free units and numeric literals exclude it.
    MIR_label_t sparse = callbacks ? label(c) : dense || ref.dense_storage || c->program->excludes_sparse_arrays ||
        !c->program->array_holes || ref.lanes == LMD_ARRAY_ITEMS ? NULL : label(c);
    if (sparse) branch_sparse_array(c, sparse, ref.owner.reg);
    if (!ref.in_bounds) branch(c, MIR_UBGE, replay ? replay : callbacks ? sparse : done, reg(c, ref.key), reg(c, size));
    MIR_reg_t element = em_load_at(&c->em,
        em_array_element_address(&c->em, ref.owner.reg, ref.key, 8), 0, MIR_T_I64, "element");
    // specialize proven arrays in hole-free units; retain the generic property fallback's CFG.
    if (!known_numbers && !dense && (replay || callbacks || c->program->array_holes || semantic(ref.owner) != K_ARRAY))
        branch(c, MIR_BEQ, replay ? replay : callbacks ? sparse : done, reg(c, element), integer(c, ITEM_JS_DELETED_SENTINEL));
    move(c, result, reg(c, integral ? em_unbox_finite_int_item(&c->em, element, 0, ref.elements.lower >= 0) :
        numeric ? to_number(c, boxed(c, element, known_numbers ? K_NUMBER : K_ANY)) :
        element), floating);
    if (present) move(c, present, integer(c, 1));
    if (length) {
        jump(c, done); put_label(c, length);
        LmdReference length_ref = ref; length_ref.key_known = true; length_ref.index = -1;
        LmdValue value = array_read(c, length_ref);
        move(c, result, reg(c, integral ? value.reg : numeric ? to_number(c, value) : box(c, value).reg), floating);
        if (present) move(c, present, integer(c, 1));
    }
    if (sparse) {
        jump(c, done); put_label(c, sparse);
        // indexed descriptors clear physical slots, so only misses need semantic lookup.
        MIR_reg_t observed = callbacks ? em_call_4(&c->em, "mvp_lmd_array_index_property", MIR_T_I64,
            MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, ref.key),
            MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), MIR_T_I64, integer(c, LMD_PROP_GET), true) :
            em_call_2(&c->em, "mvp_lmd_array_own_item", MIR_T_I64,
                MIR_T_P, reg(c, ref.owner.reg), MIR_T_I64, reg(c, ref.key), true);
        if (callbacks) check_error(c, observed);
        branch(c, MIR_BEQ, done, reg(c, observed), integer(c, ITEM_JS_DELETED_SENTINEL));
        move(c, result, reg(c, numeric ? to_number(c, boxed(c, observed)) : observed), floating);
    }
    put_label(c, done); return numeric ? LmdValue{result, present ? K_NUMBER | K_UNDEFINED : K_NUMBER,
        false, 0, integral, length ? LmdRange{} : ref.elements, present} :
        // mutually exclusive storage paths share one destination-owned scalar snapshot.
        boxed(c, !borrow_scalar || callbacks ? stable_item(c, result).reg : result,
            ref.lanes == LMD_ARRAY_ITEMS ? K_NUMBER | K_UNDEFINED : K_ANY);
}
static Item* literal_characters(MvpLmdProgram* p) {
    if (p->character_items) return p->character_items;
    Item* items = (Item*)pool_alloc(p->frontend->pool, 128 * sizeof(Item));
    if (!items) { mvp_lmd_program_diagnostic(p, NULL, "character table allocation failed"); return NULL; }
    for (int i = 0; i < 128; i++) {
        char byte = (char)i;
        String* character = get_ascii_char_string((unsigned char)i);
        if (!character) character = name_pool_create_len(p->frontend->name_pool, &byte, 1);
        if (!character) { mvp_lmd_program_diagnostic(p, NULL, "character literal allocation failed"); return NULL; }
        items[i].item = s2it(character);
    }
    // entries are static ASCII strings or frontend-owned names, never borrowed GC values.
    p->character_items = items;
    return items;
}
static LmdValue string_read(LmdCompiler* c, LmdReference ref) {
    bool ascii_literal = ref.string_literal && ref.string_literal->is_ascii;
    if (ref.key_known && ref.index == -1) {
        if (ascii_literal) return number(c, ref.string_literal->len);
        MIR_reg_t string = payload(c, ref.owner.reg);
        MIR_reg_t size = em_load_at(&c->em, string, offsetof(String, len), MIR_T_U32, "byte_length");
        MIR_label_t done = label(c);
        MIR_reg_t flags = em_load_at(&c->em, string, offsetof(String, flags), MIR_T_U8, "string_flags");
        branch_truth(c, done, op(c, MIR_AND, reg(c, flags), integer(c, 1)));
        // share the rooted length/cursor cache with character and range reads.
        move(c, size, reg(c, em_call_1(&c->em, "js_string_utf16_length", MIR_T_I64,
            MIR_T_P, reg(c, string), true)));
        put_label(c, done);
        return {size, K_NUMBER, false, 0, true, finite_range(0, UINT32_MAX)};
    }
    Item* characters = literal_characters(c->program);
    if (!characters) return boxed(c, constant(c, ITEM_JS_UNDEFINED));
    // numeric keys cannot select length; retain the character result kind through consumers.
    MIR_label_t length = ref.key_known || ref.numeric_key ? NULL : label(c), done = label(c);
    MIR_label_t slow = ascii_literal ? NULL : label(c);
    MIR_reg_t result = em_new_reg(&c->em, "string_property", MIR_T_I64);
    if (length) branch(c, MIR_BEQ, length, reg(c, ref.key), MIR_new_int_op(c->em.ctx, -1));
    MIR_reg_t string = ascii_literal ? relocated_constant(c, (uint64_t)ref.string_literal) : payload(c, ref.owner.reg);
    if (slow) {
        MIR_reg_t flags = em_load_at(&c->em, string, offsetof(String, flags), MIR_T_U8, "string_flags");
        branch_truth(c, slow, op(c, MIR_AND, reg(c, flags), integer(c, 1)), false);
    }
    move(c, result, integer(c, ITEM_JS_UNDEFINED));
    MIR_reg_t size = ascii_literal ? constant(c, ref.string_literal->len) :
        em_load_at(&c->em, string, offsetof(String, len), MIR_T_U32, "string_bytes");
    branch(c, MIR_UBGE, done, reg(c, ref.key), reg(c, size));
    MIR_reg_t address = op(c, MIR_ADD, reg(c, string), reg(c, ref.key));
    MIR_reg_t unit = em_load_at(&c->em, address, offsetof(String, chars), MIR_T_U8, "ascii_unit");
    MIR_reg_t entry = op(c, MIR_ADD, relocated(c, (uint64_t)characters),
        reg(c, op(c, MIR_LSH, reg(c, unit), integer(c, 3))));
    move(c, result, reg(c, em_load_at(&c->em, entry, 0, MIR_T_I64, "ascii_character")));
    if (slow) {
        jump(c, done); put_label(c, slow);
        MIR_reg_t at = em_call_3(&c->em, "mvp_lmd_string_at", MIR_T_I64,
            MIR_T_I64, reg(c, ref.owner.reg), MIR_T_D, reg(c, to_number(c, {ref.key, K_NUMBER, false, 0, true})),
            MIR_T_I64, integer(c, LMD_STRING_INDEX), true);
        check_error(c, at); move(c, result, reg(c, at));
    }
    if (length) {
        jump(c, done); put_label(c, length);
        LmdReference length_ref = ref; length_ref.key_known = true; length_ref.index = -1;
        move(c, result, reg(c, box(c, string_read(c, length_ref)).reg));
    }
    put_label(c, done);
    return boxed(c, result, length ? K_ANY : K_STRING | K_UNDEFINED);
}
// JS admission/coercion precedes these shared physical lane operations (D2.3.5).
static LmdValue typed_array_lanes(LmdCompiler* c, LmdValue owner, MIR_reg_t index,
        LmdValue* value = NULL, MIR_reg_t end = 0, unsigned lanes = 0, bool native = false) {
    if (!lanes || (lanes & ~7u)) lanes = 7;
    bool single = !(lanes & (lanes - 1)), integral = !(lanes & 4);
    MIR_reg_t lane = single ? 0 : em_load_at(&c->em, owner.reg, LAMBDA_GC_OFF_CONTAINER_MAP_KIND, MIR_T_U8, "numeric_lane");
    MIR_label_t done = label(c);
    bool floating_result = native && !integral;
    MIR_reg_t result = value ? 0 : em_new_reg(&c->em, "typed_element", floating_result ? MIR_T_D : MIR_T_I64);
    MIR_reg_t converted = 0;
    if (value && lanes != 4) {
        MIR_label_t floating = label(c);
        if (lanes & 4) branch(c, MIR_BEQ, floating, reg(c, lane), integer(c, ELEM_FLOAT64));
        converted = int32(c, *value);
        put_label(c, floating);
    }
    for (int i = 0; i < 3; i++) {
        if (!(lanes & (1u << i))) continue;
        ArrayNumElemType element = typed_lanes[i];
        MIR_type_t storage = em_numeric_storage_type(element);
        MIR_label_t next = label(c);
        if (!single) branch(c, MIR_BNE, next, reg(c, lane), integer(c, element));
        MIR_label_t repeat = end ? label(c) : NULL;
        if (end) {
            put_label(c, repeat);
            branch(c, MIR_UBGE, done, reg(c, index), reg(c, end));
        }
        MIR_reg_t address = em_array_element_address(&c->em, owner.reg, index,
            ELEM_TYPE_SIZE[element >> 4]);
        if (value) em_store_at(&c->em, address, 0, storage,
            storage == MIR_T_D ? to_number(c, *value) : converted);
        else {
            MIR_reg_t loaded = em_load_at(&c->em, address, 0, storage, "numeric_element");
            LmdValue v = {loaded, K_NUMBER, false, 0, storage != MIR_T_D};
            move(c, result, reg(c, native ? (floating_result ? to_number(c, v) : loaded) : box(c, v).reg), floating_result);
        }
        if (end) { move(c, index, reg(c, op(c, MIR_ADD, reg(c, index), integer(c, 1)))); jump(c, repeat); }
        else jump(c, done);
        put_label(c, next);
    }
    if (!single) fail(c, LMD_MVP_CAPABILITY, NULL);
    put_label(c, done);
    return value ? owner : native ? LmdValue{result, K_NUMBER, false, 0, integral,
        integral ? finite_range(lanes & 1 ? INT32_MIN : 0, lanes & 1 ? INT32_MAX : UINT8_MAX) : LmdRange{0, 0, 2}}
        : boxed(c, result, K_NUMBER);
}
static LmdValue typed_array_reference(LmdCompiler* c, LmdReference ref, AstNode* site,
        LmdValue* value = NULL, bool callee = false, bool numeric = false) {
    if (ref.deferred_name.reg && !(semantic(ref.owner) == K_TYPED_ARRAY && !ref.uncoerced_name)) {
        ref.key = property_key(c, ref.deferred_name, true);
        ref.key_known = false;
    } else if (ref.spelling) {
        // lexical and literal names already have an immutable typed-index classification.
        ref.index = mvp_lmd_string_key(ref.spelling, true);
        ref.key = constant(c, (uint64_t)ref.index);
        ref.key_known = true;
    } else if (ref.name) {
        ref.key = property_key(c, boxed(c, ref.name, K_STRING), true);
        ref.key_known = false;
    }
    MIR_reg_t size = em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "typed_length");
    if (ref.key_known) {
        if (ref.index == -1) {
            if (!value) return {size, K_NUMBER, false, 0, true, finite_range(0, INT53_MAX)};
            if (c->strict) fail(c, LMD_MVP_TYPE, site);
            return *value;
        }
        if (ref.index == -4 && callee && !value)
            return boxed(c, constant(c, mvp_lmd_method_token(9)));
        if (ref.index == -4) {
            fail(c, LMD_MVP_CAPABILITY, site); return boxed(c, constant(c, ITEM_JS_UNDEFINED));
        }
    }
    if (ref.key_present || (ref.key_known ? ref.index == -2 : !ref.numeric_key)) {
        unsigned result_kind = !callee && site && (site->node_type == AST_NODE_MEMBER_EXPR || site->node_type == AST_NODE_INDEX_EXPR)
            ? kind(c->program, site, c->inlining) : K_ANY;
        bool scalar = !value && !callee && result_kind && !(result_kind & ~(K_NUMBER | K_UNDEFINED));
        LmdRange bounds = scalar ? range(c->program, site, false, true) : LmdRange{};
        bool integral = scalar && !numeric && bounds.state == 1;
        bool floating = numeric || (scalar && !integral);
        MIR_reg_t present = scalar && !numeric ? constant(c, 0) : 0;
        MIR_reg_t result = value ? 0 : em_new_reg(&c->em, "typed_property", floating ? MIR_T_D : MIR_T_I64);
        auto save = [&](LmdValue output) {
            if (present) move(c, present, reg(c, output.number_present ? output.number_present :
                op(c, MIR_NE, reg(c, tag(c, output)), integer(c, LMD_TYPE_UNDEFINED))));
            move(c, result, reg(c, scalar ? scalar_reg(c, output, result_kind, integral) :
                numeric ? to_number(c, output) : box(c, output).reg), floating);
        };
        MIR_label_t named = label(c), done = label(c);
        if (!ref.key_known) {
            if (ref.key_present) branch_truth(c, named, ref.key_present, false);
            else branch(c, MIR_BEQ, named, reg(c, ref.key), integer(c, -2));
            LmdReference indexed = ref;
            indexed.numeric_key = true; indexed.key_present = 0;
            indexed.name = 0; indexed.deferred_name = {};
            LmdValue fast = typed_array_reference(c, indexed, site, value, callee, numeric);
            if (!value) save(fast);
            jump(c, done);
        }
        put_label(c, named);
        MIR_reg_t name = reference_name(c, ref);
        // named stores retain the original RHS; numeric conversion belongs only to indexed writes.
        MIR_reg_t stored = value ? box(c, *value).reg : 0;
        MIR_reg_t property = em_call_3(&c->em, value ? "mvp_lmd_property_set_fixed" : "mvp_lmd_property_get_fixed", MIR_T_I64,
            MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, name),
            MIR_T_I64, value ? reg(c, stored) : integer(c, callee), true);
        check_error(c, property);
        if (!value) {
            // numeric payloads are consumed before another safepoint; general Items retain an owned home.
            save(scalar ? boxed(c, property, result_kind) : stable_item(c, property));
        }
        put_label(c, done);
        return value ? *value : numeric ? LmdValue{result, K_NUMBER} : scalar ?
            LmdValue{result, result_kind, false, 0, integral, bounds, present} : boxed(c, result, result_kind);
    }
    bool native = !value && !callee;
    bool integral = native && ref.lanes && !(ref.lanes & ~3u) && (!numeric || ref.in_bounds);
    bool floating = native && !integral;
    MIR_reg_t present = native && (!numeric || integral) ? constant(c, 0) : 0;
    MIR_reg_t result = floating ? to_number(c, number(c, NAN)) : constant(c, integral ? 0 : ITEM_JS_UNDEFINED);
    MIR_label_t length = label(c), fill = label(c), unsupported = label(c), done = label(c);
    bool named_key = !ref.key_known && !ref.numeric_key;
    if (ref.key_present) {
        MIR_label_t present_key = label(c);
        branch_truth(c, present_key, ref.key_present);
        fail(c, LMD_MVP_CAPABILITY, site); put_label(c, present_key);
    }
    if (named_key) {
        branch(c, MIR_BEQ, length, reg(c, ref.key), MIR_new_int_op(c->em.ctx, -1));
        branch(c, MIR_BEQ, fill, reg(c, ref.key), MIR_new_int_op(c->em.ctx, -4));
        branch(c, MIR_BEQ, unsupported, reg(c, ref.key), MIR_new_int_op(c->em.ctx, -2));
    }
    // even an invalid canonical numeric index performs ToNumber on the RHS.
    LmdValue stored = value ? *value : LmdValue{};
    if (value && semantic(stored) != K_NUMBER && !(stored.integer && stored.number_present))
        stored = {to_number(c, stored), K_NUMBER};
    if (!ref.in_bounds) branch(c, MIR_UBGE, done, reg(c, ref.key), reg(c, size));
    LmdValue accessed = typed_array_lanes(c, ref.owner, ref.key, value ? &stored : NULL, 0, ref.lanes, native);
    if (ref.in_bounds) return value ? *value : accessed;
    if (!value) move(c, result, reg(c, floating ? to_number(c, accessed) : accessed.reg), floating);
    if (present) move(c, present, integer(c, 1));
    if (named_key) {
        jump(c, done);
        put_label(c, length);
        if (value) { if (c->strict) fail(c, LMD_MVP_TYPE, site); }
        else {
            LmdValue length_value = {size, K_NUMBER, false, 0, true};
            move(c, result, reg(c, integral ? size : native ? to_number(c, length_value) : box(c, length_value).reg), floating);
            if (present) move(c, present, integer(c, 1));
        }
        jump(c, done);
        put_label(c, fill);
        if (callee && !value) { move(c, result, integer(c, mvp_lmd_method_token(9))); jump(c, done); }
        put_label(c, unsupported); fail(c, LMD_MVP_CAPABILITY, site);
    }
    put_label(c, done); return value ? *value : native ?
        LmdValue{result, present ? K_NUMBER | K_UNDEFINED : K_NUMBER, false, 0, integral,
            named_key ? LmdRange{} : accessed.range, present} :
        boxed(c, result, callee ? K_ANY : K_NUMBER | K_UNDEFINED);
}
static LmdValue sequence_reference(LmdCompiler* c, LmdReference ref, unsigned owner_kind,
        AstNode* site, bool callee, bool borrow_scalar = false, bool numeric = false) {
    int method = ref.spelling ? mvp_lmd_builtin_method(ref.spelling,
        owner_kind == K_ARRAY ? LMD_TYPE_ARRAY : LMD_TYPE_STRING) : 0;
    if (callee && method && method < LMD_METHOD_STRING_CONCAT && owner_kind == K_STRING &&
            !c->program->primitive_method_overrides)
        return boxed(c, constant(c, mvp_lmd_method_token(method)));
    if (callee && method && owner_kind == K_ARRAY && !c->program->array_method_overrides)
        return boxed(c, constant(c, mvp_lmd_method_token(method)));
    if ((owner_kind == K_ARRAY || c->program->iterators || (owner_kind == K_STRING && c->program->primitives)) && (ref.name || ref.deferred_name.reg) &&
            !(ref.key_known && ref.index >= -1)) {
        MIR_label_t indexed = ref.key_known ? NULL : label(c), done = label(c);
        MIR_reg_t result = em_new_reg(&c->em, "array_property", MIR_T_I64);
        if (!ref.key_known) branch(c, MIR_BGE, indexed, reg(c, ref.key), integer(c, -1));
        if (callee && method && owner_kind == K_ARRAY && !c->program->property_callbacks) {
            MIR_label_t attributes = label(c);
            branch(c, MIR_BNE, attributes, reg(c, em_load_at(&c->em, ref.owner.reg,
                LAMBDA_GC_OFF_MAP_TYPE, MIR_T_I64, "array_attributes")), integer(c, 0));
            move(c, result, integer(c, mvp_lmd_method_token(method))); jump(c, done);
            put_label(c, attributes);
        }
        MIR_reg_t value = c->program->library_active ?
            em_call_4(&c->em, c->program->property_callbacks ?
                "mvp_lmd_array_method_value" : "mvp_lmd_array_method_value_fixed", MIR_T_I64, MIR_T_P, reg(c, c->unit),
                MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, reference_name(c, ref)), MIR_T_I64, integer(c, callee), true) :
            property_access(c, callee ? LMD_PROP_CALLEE : LMD_PROP_GET, ref.owner.reg, reference_name(c, ref));
        check_error(c, value);
        move(c, result, reg(c, value)); jump(c, done);
        // a statically named property has no indexed alternative or its scalar homes.
        if (indexed) {
            put_label(c, indexed);
            move(c, result, reg(c, box(c, owner_kind == K_ARRAY ? array_read(c, ref, true, numeric) : string_read(c, ref)).reg));
        }
        // snapshot after the branch joins, before a later operand can mutate the source owner.
        put_label(c, done); return boxed(c, borrow_scalar || callee ? result : stable_item(c, result).reg);
    }
    if (!callee || (ref.key_known && ref.index >= -1)) {
        // invalid numeric keys fail the unsigned bounds guard and preserve the optional lane.
        if (!(owner_kind == K_ARRAY && ((ref.dense_storage && c->dense_loop) ||
                (ref.numeric_key && !c->program->array_named_properties))))
            array_key_check(c, ref, site);
        return owner_kind == K_ARRAY ? array_read(c, ref, borrow_scalar, numeric) : string_read(c, ref);
    }
    if (method) return boxed(c, constant(c, mvp_lmd_method_token(method)));
    MIR_label_t indexed = label(c), done = label(c);
    MIR_reg_t result = em_new_reg(&c->em, "sequence_property", MIR_T_I64);
    branch(c, MIR_BGE, indexed, reg(c, ref.key), MIR_new_int_op(c->em.ctx, -1));
    MIR_reg_t member = property_access(c, LMD_PROP_CALLEE, ref.owner.reg, ref.name);
    check_error(c, member); move(c, result, reg(c, member)); jump(c, done);
    put_label(c, indexed);
    move(c, result, reg(c, box(c, owner_kind == K_ARRAY ? array_read(c, ref) : string_read(c, ref)).reg));
    put_label(c, done); return boxed(c, result);
}
static void branch_virtual_object(LmdCompiler* c, MIR_reg_t type, MIR_label_t target) {
    // public realms admit all host virtual carriers; closed units retain their proven surface.
    if (c->program->promises || c->program->module_realm)
        branch(c, MIR_BEQ, target, reg(c, type), integer(c, LMD_TYPE_VMAP));
    if (c->program->module_realm) {
        branch(c, MIR_BEQ, target, reg(c, type), integer(c, LMD_TYPE_VARRAY));
        branch(c, MIR_BEQ, target, reg(c, type), integer(c, LMD_TYPE_VELMT));
    }
}
// A promoted unit can receive a JS view, not just an ArrayNum. Recheck
// the carrier on each access and let the view kernel refresh its bounds.
static void guard_indexed_view(LmdCompiler* c, LmdReference ref, MIR_label_t miss) {
    branch(c, MIR_UBGT, miss, reg(c, ref.key), integer(c, INT32_MAX));
    em_guard_container(&c->em, ref.owner.reg, LMD_TYPE_MAP, miss);
    branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, ref.owner.reg,
        LAMBDA_GC_OFF_CONTAINER_MAP_KIND, MIR_T_U8, "indexed_map_kind")), integer(c, MAP_KIND_TYPED_ARRAY));
}

static LmdValue read_reference(LmdCompiler* c, LmdReference ref, AstNode* site, bool callee = false,
        bool borrow_scalar = false, bool numeric = false) {
    if (ref.invalid_target) return boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
    if (ref.eval_reference) return eval_reference_operation(c, ref.eval_reference, JS_INTERP_REFERENCE_GET);
    if (ref.private_element) {
        MIR_reg_t result = em_call_4(&c->em, "mvp_lmd_private_element", MIR_T_I64,
            MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, ref.name), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED),
            MIR_T_I64, integer(c, LMD_PRIVATE_GET), true);
        check_error(c, result); return stable_item(c, result);
    }
    if (ref.with_object) return with_reference_operation(c, ref, site, LMD_PROP_GET);
    if (ref.receiver) {
        MIR_reg_t result = em_call_5(&c->em, "mvp_lmd_property_with_receiver", MIR_T_I64,
            MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, ref.name), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED),
            MIR_T_I64, integer(c, LMD_PROP_GET), MIR_T_I64, reg(c, ref.receiver), true);
        check_error(c, result); return stable_item(c, result);
    }

    LmdFunction* active = c->inlining ? c->inlining->function : c->function;
    LmdRegionRead* read = numeric_region_read(c->program, active->numeric_region, site);
    if (read && c->inlining && c->inlining->region == read->region)
        return c->inlining->region_values[read->index];
    if (!ref.key) return read_binding(c, ref.binding, site, borrow_scalar);
    if (LmdScalarField* field = scalar_reference(ref)) return read_local_value(c, field->value);
    if (ref.guarded && ref.field) return field_read(c, ref);
    unsigned k = semantic(ref.owner);
    if (k == K_TYPED_ARRAY) return typed_array_reference(c, ref, site, NULL, callee, numeric);
    if (k == K_ARRAY || k == K_STRING) {
        return sequence_reference(c, ref, k, site, callee, borrow_scalar, numeric);
    }
    if (callee && k == K_MAP && ref.spelling && !c->program->map_method_overrides) {
        // the closed-unit write proof excludes own method replacements; iterators still need Function values.
        int method = mvp_lmd_builtin_method(ref.spelling);
        if (method && (!c->program->iterators || method <= 5))
            return boxed(c, constant(c, mvp_lmd_method_token(method)));
    }
    if (callee && (k == K_NUMBER || k == K_BIGINT) && ref.spelling && !c->program->primitive_method_overrides) {
        int method = mvp_lmd_builtin_method(ref.spelling, k == K_BIGINT ? LMD_TYPE_DECIMAL : LMD_TYPE_FLOAT);
        if (method) return boxed(c, constant(c, mvp_lmd_method_token(method)));
    }
    bool consume = numeric && c->program->receiver_abi;
    // cold host reads use the same complete reader without emitting every carrier arm.
    if (compact_mixed_read(c, k) && !ref.guarded && !ref.plan && !ref.shapes.count &&
            ref.name && !ref.deferred_name.reg && !ref.uncoerced_name) {
        // compact generic reads share runtime dispatch; specialized and deferred-key proofs stay intact.
        MIR_reg_t value = em_call_4(&c->em, "mvp_lmd_property_read", MIR_T_I64,
            MIR_T_P, reg(c, c->unit), MIR_T_I64, reg(c, ref.owner.reg),
            MIR_T_I64, reg(c, ref.name), MIR_T_I64, integer(c, callee), true);
        check_error(c, value);
        unsigned result_kind = !callee && site && (site->node_type == AST_NODE_MEMBER_EXPR || site->node_type == AST_NODE_INDEX_EXPR)
            ? kind(c->program, site, c->inlining) : K_ANY;
        // the single result owns its scalar before any later operand can mutate the property.
        LmdValue result = boxed(c, (result_kind & K_NUMBER) ? stable_item(c, value).reg : value, result_kind);
        return consume ? LmdValue{to_number(c, result), K_NUMBER} : result;
    }
    MIR_reg_t result = em_new_reg(&c->em, "property", consume ? MIR_T_D : MIR_T_I64);
    auto save = [&](LmdValue value) {
        move(c, result, reg(c, consume ? to_number(c, value) : box(c, value).reg), consume);
    };
    MIR_label_t array = label(c), string = label(c), typed = label(c), object = label(c), done = label(c);
    if (k != K_OBJECT && k != K_MAP) {
        MIR_reg_t tid = tag(c, ref.owner);
        branch(c, MIR_BEQ, array, reg(c, tid), integer(c, LMD_TYPE_ARRAY));
        branch(c, MIR_BEQ, string, reg(c, tid), integer(c, LMD_TYPE_STRING));
        branch(c, MIR_BEQ, typed, reg(c, tid), integer(c, LMD_TYPE_ARRAY_NUM));
        branch(c, MIR_BEQ, object, reg(c, tid), integer(c, LMD_TYPE_MAP));
        branch_virtual_object(c, tid, object);
        if (c->program->symbols) branch(c, MIR_BEQ, object, reg(c, tid), integer(c, LMD_TYPE_SYMBOL));
        if (c->program->receiver_abi) branch(c, MIR_BEQ, object, reg(c, tid), integer(c, LMD_TYPE_FUNC));
        // planned Number prototypes can supply inherited names beyond the fixed native method catalog.
        if (c->program->primitives || (callee && (!ref.spelling || mvp_lmd_builtin_method(ref.spelling, LMD_TYPE_FLOAT) ||
                named(ref.spelling, "toLocaleString")))) {
            branch(c, MIR_BEQ, object, reg(c, tid), integer(c, LMD_TYPE_FLOAT));
            branch(c, MIR_BEQ, object, reg(c, tid), integer(c, LMD_TYPE_INT));
        }
        // compact calls read an ordinary Function value; primitive receivers still use their realm prototypes.
        if (c->program->primitives)
            branch(c, MIR_BEQ, object, reg(c, tid), integer(c, LMD_TYPE_BOOL));
        if (c->program->bigints && (c->program->primitives || (callee && (!ref.spelling || named(ref.spelling, "toString") ||
                named(ref.spelling, "toLocaleString")))))
            branch(c, MIR_BEQ, object, reg(c, tid), integer(c, LMD_TYPE_DECIMAL));
        property_failure(c, ref.owner, site);
        put_label(c, array);
        // immediate conversion consumes the borrowed scalar before another operand can mutate it.
        save(sequence_reference(c, ref, K_ARRAY, site, callee, borrow_scalar || consume, consume)); jump(c, done);
        put_label(c, string);
        save(sequence_reference(c, ref, K_STRING, site, callee, borrow_scalar || consume, consume)); jump(c, done);
        put_label(c, typed);
        save(typed_array_reference(c, ref, site, NULL, callee)); jump(c, done);
    }
    put_label(c, object);
    if (promoted_index_loop(c) && ref.deferred_name.reg && (k & (K_OBJECT | K_MAP))) {
        MIR_label_t ordinary = label(c);
        guard_indexed_view(c, ref, ordinary);
        MIR_reg_t index = op(c, MIR_OR, reg(c, ref.key), integer(c, i2it(0)));
        MIR_reg_t element = em_call_2(&c->em, "js_typed_array_get", MIR_T_I64,
            MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, index), true);
        check_error(c, element);
        save(boxed(c, element)); jump(c, done); put_label(c, ordinary);
    }
    if (callee && ref.method && (!c->program->iterators || ref.method <= 5)) {
        MIR_label_t miss = label(c);
        // capture the builtin before arguments run; the empty attribute shape excludes own overrides.
        TypeMap* shape = c->program->iterators ? &c->program->library->map.shape : c->program->roots[1];
        em_guard_map_shape(&c->em, ref.owner.reg, relocated_constant(c, (uint64_t)shape), miss,
            k == K_OBJECT || k == K_MAP);
        move(c, result, integer(c, mvp_lmd_method_token(ref.method))); jump(c, done);
        put_label(c, miss);
    }
    LmdShapeSet shapes = ref.shapes.count ? ref.shapes : LmdShapeSet{ref.plan ? 1 : 0, {ref.plan}};
    if (c->program->deletes_properties && shapes.count && !callee && site &&
            enclosing_loop(c->program, site, active, true)) {
        // predicted successors are fixed before execution; every field load still guards shape identity.
        int originals = shapes.count;
        for (int i = 0; i < c->program->objects->length && shapes.count < 4; i++) {
            LmdObjectPlan* plan = (LmdObjectPlan*)c->program->objects->data[i];
            if (plan->literal->node_type != AST_NODE_UNARY) continue;
            for (int j = 0; j < originals; j++)
                if (((LmdDeletedShapePlan*)plan)->source == shapes.plans[j])
                    shape_union(&shapes, {1, {plan}});
        }
    }
    for (int i = 0; i < shapes.count; i++) {
        LmdReference candidate = ref; candidate.plan = shapes.plans[i];
        if (ref.spelling) candidate.field = typemap_hash_lookup(candidate.plan->blueprint,
            ref.spelling->chars, ref.spelling->len);
        if (!candidate.field) continue;
        MIR_label_t miss = label(c);
        em_guard_map_shape(&c->em, ref.owner.reg, planned_shape(c, candidate.plan), miss,
            k == K_OBJECT || k == K_MAP);
        save(field_read(c, candidate)); jump(c, done);
        put_label(c, miss);
    }
    auto prototype_method = [&](MIR_reg_t prototype, MIR_reg_t expected,
            ShapeEntry* field, MIR_label_t miss) {
        em_guard_map_shape(&c->em, prototype, expected, miss, false);
        LmdReference predicted = {}; predicted.owner = boxed(c, prototype, K_OBJECT);
        predicted.field = field;
        LmdValue method = field_read(c, predicted);
        // a nullable packed function must take canonical decoding rather than publish a zero Item.
        branch_truth(c, miss, method.reg, false);
        save(method); jump(c, done);
    };
    if (callee && ref.spelling && repeated_execution(c) && !compact_property_dispatch(c)) {
        MvpLmdClass* classes[4]; ShapeEntry* fields[4]; int count = 0;
        bool overflow = false;
        for (int i = 0; c->program->classes && i < c->program->classes->length; i++) {
            MvpLmdClass* cls = (MvpLmdClass*)c->program->classes->data[i];
            ShapeEntry* field = cls->dynamic ? NULL : typemap_hash_lookup(&cls->prototype_shape,
                ref.spelling->chars, ref.spelling->len);
            if (!field || field->type->type_id != LMD_TYPE_FUNC || (field->flags & JSPD_IS_ACCESSOR)) continue;
            if (count == 4) { overflow = true; break; }
            classes[count] = cls; fields[count++] = field;
        }
        if (count > 1 || overflow) {
            // apply the guard budget after source provenance, so unrelated classes cannot erase it.
            AstNode* member = site && site->node_type == AST_NODE_CALL_EXPR ? ((AstCallNode*)site)->callee : site;
            AstNode* receiver = member && (member->node_type == AST_NODE_MEMBER_EXPR || member->node_type == AST_NODE_INDEX_EXPR)
                ? ((AstFieldNode*)member)->object : NULL;
            int narrowed = predicted_method_classes(c->program, receiver, ref.spelling, classes, fields);
            if (narrowed || overflow) count = narrowed;
        }
        if (count) {
            MIR_label_t miss = label(c), admitted = label(c);
            em_guard_container(&c->em, ref.owner.reg, LMD_TYPE_MAP, miss);
            MIR_reg_t shape = em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_MAP_TYPE, MIR_T_I64, "method_shape");
            branch(c, MIR_BEQ, miss, reg(c, shape), integer(c, 0));
            TypeMap marker = {};
            MIR_reg_t nominal = em_load_at(&c->em, shape,
                (char*)&marker.nominal - (char*)&marker, MIR_T_I64, "method_nominal");
            for (int i = 0; i < count; i++)
                branch(c, i + 1 == count ? MIR_BNE : MIR_BEQ, i + 1 == count ? miss : admitted,
                    reg(c, nominal), relocated(c, (uint64_t)&classes[i]->nominal));
            put_label(c, admitted);
            // source nominal identity selects a candidate; a live own shadow still wins.
            MIR_reg_t own = em_call_2(&c->em, "typemap_hash_lookup_key", MIR_T_P,
                MIR_T_P, reg(c, shape), MIR_T_P, reg(c, payload(c, reference_name(c, ref))), true);
            branch_truth(c, miss, own);
            MIR_reg_t actual = 0;
            if (c->program->property_callbacks) {
                actual = em_call_1(&c->em, "mvp_lmd_get_prototype", MIR_T_I64,
                    MIR_T_I64, reg(c, ref.owner.reg), true);
                check_error(c, actual);
            }
            for (int i = 0; i < count; i++) {
                MIR_label_t next = i + 1 == count ? miss : label(c);
                if (count > 1) branch(c, MIR_BNE, next, reg(c, nominal),
                    relocated(c, (uint64_t)&classes[i]->nominal));
                MIR_reg_t prototype = actual;
                if (!prototype) {
                    // the existing closed-unit proof excludes prototype replacement and foreign newTarget.
                    MIR_reg_t values = em_load_at(&c->em, relocated_constant(c, (uint64_t)&classes[i]->values),
                        0, MIR_T_I64, "method_values");
                    prototype = em_load_at(&c->em, values, sizeof(Item), MIR_T_I64, "method_prototype");
                }
                prototype_method(prototype, relocated_constant(c, (uint64_t)&classes[i]->prototype_shape), fields[i], miss);
                if (next != miss) put_label(c, next);
            }
            put_label(c, miss);
        }
    }
    if (callee && ref.spelling && c->program->function_construction &&
            repeated_execution(c) && !compact_property_dispatch(c)) {
        LmdObjectPlan* plans[4]; ShapeEntry* fields[4]; int count = 0;
        for (int i = 0; i < c->program->objects->length; i++) {
            LmdObjectPlan* plan = (LmdObjectPlan*)c->program->objects->data[i];
            if (!plan->prototype_owner) continue;
            ShapeEntry* field = typemap_hash_lookup(plan->blueprint, ref.spelling->chars, ref.spelling->len);
            if (!field || field->type->type_id != LMD_TYPE_FUNC || (field->flags & JSPD_IS_ACCESSOR)) continue;
            if (count == 4) { count = 0; break; }
            plans[count] = plan; fields[count++] = field;
        }
        if (count) {
            MIR_label_t miss = label(c);
            MIR_reg_t constructor = 0;
            MIR_reg_t shape = guard_function_instance(c, ref.owner.reg, miss, &constructor);
            MIR_reg_t entry = em_load_at(&c->em, constructor, offsetof(Function, ptr), MIR_T_I64, "prototype_constructor");
            MIR_label_t admitted = label(c);
            for (int i = 0; i < count; i++)
                branch(c, i + 1 == count ? MIR_BNE : MIR_BEQ, i + 1 == count ? miss : admitted,
                    reg(c, entry), MIR_new_ref_op(c->em.ctx, plans[i]->prototype_owner->forward));
            put_label(c, admitted);
            // the live own descriptor wins even when it shadows a source prototype method.
            MIR_reg_t field = em_call_2(&c->em, "typemap_hash_lookup_key", MIR_T_P,
                MIR_T_P, reg(c, shape), MIR_T_P, reg(c, payload(c, reference_name(c, ref))), true);
            branch_truth(c, miss, field);
            MIR_reg_t prototype = em_call_1(&c->em, "mvp_lmd_get_prototype", MIR_T_I64,
                MIR_T_I64, reg(c, ref.owner.reg), true);
            check_error(c, prototype);
            for (int i = 0; i < count; i++) {
                MIR_label_t next = i + 1 == count ? miss : label(c);
                // load the live method before arguments; same-shaped replacements remain observable.
                prototype_method(prototype, planned_shape(c, plans[i]), fields[i], next);
                if (next != miss) put_label(c, next);
            }
            put_label(c, miss);
        }
    }
    MIR_reg_t name = reference_name(c, ref), own_value = 0;
    MIR_label_t own_done = NULL;
    if (!callee && k == K_OBJECT && !c->program->receiver_abi && !c->program->property_callbacks) {
        // a closed ordinary-map unit needs no repeated carrier admission for a present own field.
        MIR_label_t missing = label(c); own_done = label(c);
        own_value = em_new_reg(&c->em, "own_property", MIR_T_I64);
        MIR_reg_t shape = em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_MAP_TYPE, MIR_T_I64, "own_shape");
        MIR_reg_t field = em_call_2(&c->em, "typemap_hash_lookup_key", MIR_T_P,
            MIR_T_P, reg(c, shape), MIR_T_P, reg(c, payload(c, name)), true);
        branch_truth(c, missing, field, false);
        MIR_reg_t data = em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_MAP_DATA, MIR_T_I64, "own_data");
        MIR_reg_t item = em_call_2(&c->em, "map_shape_field_to_item", MIR_T_I64,
            MIR_T_P, reg(c, data), MIR_T_P, reg(c, field), true);
        move(c, own_value, reg(c, item)); jump(c, own_done); put_label(c, missing);
    }
    bool computed_own = false;
    if (!ref.key_known && site && (site->node_type == AST_NODE_MEMBER_EXPR || site->node_type == AST_NODE_INDEX_EXPR)) {
        auto* member = (AstFieldNode*)site;
        // numeric keys retain their indexed path without an unrelated own-field head.
        computed_own = member->computed && kind(c->program, member->property, c->inlining) != K_NUMBER;
    }
    MIR_reg_t value = property_access(c, callee ? LMD_PROP_CALLEE : LMD_PROP_GET,
        ref.owner.reg, name, 0, ref.spelling, consume, NULL, false, k, computed_own);
    if (own_done) { move(c, own_value, reg(c, value)); put_label(c, own_done); value = own_value; }
    if (consume) { move(c, result, reg(c, value), true); put_label(c, done); return {result, K_NUMBER}; }
    unsigned result_kind = !callee && site && (site->node_type == AST_NODE_MEMBER_EXPR || site->node_type == AST_NODE_INDEX_EXPR)
        ? kind(c->program, site, c->inlining) : K_ANY;
    check_error(c, value); move(c, result, reg(c, (result_kind & K_NUMBER) ? stable_item(c, value).reg : value));
    put_label(c, done); return boxed(c, result, result_kind);
}
static void array_index_write(LmdCompiler* c, LmdReference ref, LmdValue value,
        bool initialize = false, int64_t reserved_slots = 0) {
    bool guarded_write = !initialize && ref.dense_storage && c->dense_loop && c->dense_loop->element_writes;
    bool callbacks = c->program->property_callbacks && !initialize && !guarded_write;
    // a fresh literal reserves two slots per item, including a possible scalar home.
    bool reserved = initialize && ref.key_known && ref.index >= 0 && ref.index < reserved_slots;
    bool scalar_home = !value.integer && (semantic(value) & K_NUMBER);
    LmdValue item = box(c, value);
    if (reserved && !scalar_home) {
        // the reserved direct path needs neither fallback labels nor scalar-home checks.
        em_store_at(&c->em, em_array_element_address(&c->em, ref.owner.reg, ref.key, 8), 0, MIR_T_I64, item.reg);
        em_store_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, constant(c, ref.index + 1));
        return;
    }
    MIR_reg_t size = reserved ? 0 : em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "length");
    MIR_label_t done = label(c), slow = label(c), store = label(c);
    // the entry proof excludes indexed hooks; bounds must fail before the iteration's sole store.
    if (guarded_write) branch(c, MIR_UBGE, c->dense_loop->bail, reg(c, ref.key), reg(c, size));
    if (!initialize && !ref.dense_storage && (callbacks || (c->program->array_holes && ref.lanes != LMD_ARRAY_ITEMS)))
        branch_sparse_array(c, slow, ref.owner.reg);
    if (!reserved && callbacks) branch(c, MIR_UBGE, slow, reg(c, ref.key), reg(c, size));
    if (callbacks) {
        MIR_reg_t current = em_load_at(&c->em, em_array_element_address(&c->em, ref.owner.reg, ref.key, 8), 0, MIR_T_I64, "own_element");
        branch(c, MIR_BEQ, slow, reg(c, current), integer(c, ITEM_JS_DELETED_SENTINEL));
    }
    // only out-of-band Numbers require an owned scalar home; zero sentinels store verbatim.
    if (scalar_home) {
        MIR_reg_t wide_tag = op(c, MIR_URSH, reg(c, item.reg), integer(c, 56));
        MIR_label_t immediate = label(c);
        branch(c, MIR_BNE, immediate, reg(c, wide_tag), integer(c, LMD_TYPE_FLOAT));
        branch(c, MIR_UBGT, slow, reg(c, item.reg), integer(c, ITEM_FLOAT_N0)); put_label(c, immediate);
    }
    if (!reserved) {
        branch(c, MIR_UBLT, store, reg(c, ref.key), reg(c, size));
        branch(c, MIR_BNE, slow, reg(c, ref.key), reg(c, size));
        MIR_reg_t capacity = em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_LIST_CAPACITY, MIR_T_I64, "capacity");
        MIR_reg_t extra = em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_LIST_EXTRA, MIR_T_I64, "tail_homes");
        branch(c, MIR_UBGE, slow, reg(c, size), reg(c, op(c, MIR_SUB, reg(c, capacity), reg(c, extra))));
        // only append changes length; no safepoint occurs before the owned slot is installed.
        em_store_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64,
            op(c, MIR_ADD, reg(c, size), integer(c, 1)));
    }
    put_label(c, store);
    em_store_at(&c->em, em_array_element_address(&c->em, ref.owner.reg, ref.key, 8), 0, MIR_T_I64, item.reg);
    if (reserved) em_store_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64,
        constant(c, ref.index + 1));
    jump(c, done);
    put_label(c, slow);
    MIR_reg_t stored = callbacks ? em_call_4(&c->em, "mvp_lmd_array_index_property", MIR_T_I64,
        MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, ref.key), MIR_T_I64, reg(c, item.reg),
        MIR_T_I64, integer(c, LMD_PROP_SET | (c->strict ? LMD_PROP_STRICT : 0)), true) :
        em_call_3(&c->em, "mvp_lmd_array_store", MIR_T_I64, MIR_T_I64,
            reg(c, ref.owner.reg), MIR_T_I64, reg(c, ref.key), MIR_T_I64, reg(c, item.reg), true);
    check_error(c, stored); put_label(c, done);
}
static void array_length_write(LmdCompiler* c, LmdReference ref, LmdValue value, AstNode* site) {
    if (c->program->property_callbacks) {
        MIR_reg_t result = em_call_4(&c->em, "mvp_lmd_array_index_property", MIR_T_I64,
            MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, integer(c, -1),
            MIR_T_I64, reg(c, box(c, value).reg), MIR_T_I64, integer(c, LMD_PROP_SET | (c->strict ? LMD_PROP_STRICT : 0)), true);
        check_error(c, result); return;
    }
    MIR_reg_t d = to_number(c, value);
    MIR_label_t range_error = label(c), capability = label(c), done = label(c);
    MIR_reg_t i = integer_lane(c, d, 0, UINT32_MAX, range_error, true);
    MIR_reg_t size = em_load_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "old_length");
    branch_sparse_array(c, capability, ref.owner.reg);
    branch(c, MIR_UBGT, capability, reg(c, i), reg(c, size));
    em_store_at(&c->em, ref.owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, i); jump(c, done);
    put_label(c, range_error); fail(c, LMD_MVP_RANGE, site);
    put_label(c, capability);
    MIR_reg_t resized = em_call_2(&c->em, "mvp_lmd_array_resize", MIR_T_I64,
        MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, i), true);
    check_error(c, resized); put_label(c, done);
}
static void write_reference(LmdCompiler* c, LmdReference ref, LmdValue value, AstNode* site) {
    if (ref.invalid_target) return;
    if (ref.global_presence) {
        // a RHS-created global does not resolve the previously captured strict reference.
        MIR_label_t present = label(c);
        branch(c, MIR_BNE, present, reg(c, ref.global_presence), integer(c, ITEM_FALSE));
        fail(c, LMD_MVP_REFERENCE, site); put_label(c, present);
    }
    if (ref.eval_reference) {
        eval_reference_operation(c, ref.eval_reference, JS_INTERP_REFERENCE_SET, 0, box(c, value).reg); return;
    }
    if (ref.private_element) {
        MIR_reg_t result = em_call_4(&c->em, "mvp_lmd_private_element", MIR_T_I64,
            MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, ref.name), MIR_T_I64, reg(c, box(c, value).reg),
            MIR_T_I64, integer(c, LMD_PRIVATE_SET), true);
        check_error(c, result); return;
    }
    if (ref.with_object) { with_reference_operation(c, ref, site, LMD_PROP_SET, value); return; }
    if (ref.uncoerced_name) {
        // pattern references retain the key value; PutValue converts it after the source/default effects.
        MIR_label_t valid = label(c);
        branch_truth(c, valid, nullish(c, ref.owner), false); fail(c, LMD_MVP_TYPE, site); put_label(c, valid);
        // numeric keys have no conversion effects; retain their index lane until a named lookup needs spelling.
        // repeated closed sites amortize the Number guard; reflective sites keep one canonical-key path.
        bool repeated_primitive = (repeated_execution(c) && !c->program->coercion_callbacks) ||
            promoted_index_loop(c);
        LmdValue key = canonical_key(c, ref.deferred_name,
            !ref.receiver && (semantic(ref.deferred_name) == K_NUMBER || repeated_primitive));
        // a canonical string/Symbol already has its spelling; only preserved Numbers need deferred naming.
        bool deferred_number = !ref.receiver && (semantic(key) & K_NUMBER);
        ref.name = deferred_number ? 0 : key.reg;
        ref.deferred_name = deferred_number ? key : LmdValue{}; ref.uncoerced_name = false;
        ref.numeric_key = semantic(key) == K_NUMBER;
        ref.key = property_key(c, key, semantic(ref.owner) == K_TYPED_ARRAY);
    }
    if (ref.receiver) {
        MIR_reg_t result = em_call_5(&c->em, "mvp_lmd_property_with_receiver", MIR_T_I64,
            MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, ref.name), MIR_T_I64, reg(c, box(c, value).reg),
            MIR_T_I64, integer(c, LMD_PROP_SET | (c->strict ? LMD_PROP_STRICT : 0)), MIR_T_I64, reg(c, ref.receiver), true);
        check_error(c, result); return;
    }

    if (!ref.key) { write_binding(c, ref.binding, value, site); return; }
    if (LmdScalarField* field = scalar_reference(ref)) { scalar_field_write(c, field, value); return; }
    MIR_label_t done = label(c), object = label(c);
    unsigned k = semantic(ref.owner);
    // satellites receive foreign carriers through the full property ABI;
    // closed units may instead pair fixed named storage with fixed reads.
    if (c->program->satellite_script && (ref.numeric_key || inside_loop(c)) &&
            ref.deferred_name.reg && (k & (K_OBJECT | K_MAP))) {
        MIR_label_t ordinary = label(c);
        guard_indexed_view(c, ref, ordinary);
        // the index lane has already canonicalized Number -0 and excluded "-0".
        MIR_reg_t index = to_number(c, {ref.key, K_NUMBER, false, 0, true});
        MIR_reg_t stored = em_call_3(&c->em, "mvp_lmd_typed_array_store", MIR_T_I64,
            MIR_T_I64, reg(c, ref.owner.reg), MIR_T_D, reg(c, index),
            MIR_T_I64, reg(c, box(c, value).reg), true);
        check_error(c, stored); jump(c, done); put_label(c, ordinary);
    }
    if (k == K_TYPED_ARRAY) { typed_array_reference(c, ref, site, &value); put_label(c, done); return; }
    if (k & K_TYPED_ARRAY) {
        MIR_label_t ordinary = label(c);
        branch(c, MIR_BNE, ordinary, reg(c, tag(c, ref.owner)), integer(c, LMD_TYPE_ARRAY_NUM));
        typed_array_reference(c, ref, site, &value); jump(c, done); put_label(c, ordinary);
    }
    if (k == K_OBJECT || k == K_MAP || (c->program->receiver_abi && k == K_FUNCTION)) jump(c, object);
    else if (k != K_ARRAY) {
        MIR_reg_t type = tag(c, ref.owner);
        branch(c, MIR_BEQ, object, reg(c, type), integer(c, LMD_TYPE_MAP));
        branch_virtual_object(c, type, object);
        if (c->program->receiver_abi && (k & K_FUNCTION))
            branch(c, MIR_BEQ, object, reg(c, type), integer(c, LMD_TYPE_FUNC));
    }
    if (k != K_ARRAY) {
        MIR_label_t array = label(c);
        branch(c, MIR_BEQ, array, reg(c, tag(c, ref.owner)), integer(c, LMD_TYPE_ARRAY));
        if (c->program->library_active && (k & (K_STRING | K_NUMBER | K_BOOL | K_BIGINT | K_SYMBOL))) {
            // primitive PutValue boxes the lookup base while preserving the original setter receiver.
            MIR_reg_t stored = em_call_5(&c->em, "mvp_lmd_property_with_receiver", MIR_T_I64,
                MIR_T_I64, reg(c, ref.owner.reg), MIR_T_I64, reg(c, reference_name(c, ref)),
                MIR_T_I64, reg(c, box(c, value).reg),
                MIR_T_I64, integer(c, LMD_PROP_SET | (c->strict ? LMD_PROP_STRICT : 0)),
                MIR_T_I64, reg(c, ref.owner.reg), true);
            check_error(c, stored); jump(c, done);
        } else property_failure(c, ref.owner, site);
        put_label(c, array);
    }
    if (ref.name || ref.deferred_name.reg) {
        if (ref.key_known && ref.index < -1) jump(c, object);
        else if (!ref.key_known) branch(c, MIR_BLT, object, reg(c, ref.key), integer(c, -1));
    } else if (!(ref.dense_storage && c->dense_loop && c->dense_loop->element_writes)) array_key_check(c, ref, site);
    // numeric keys cannot spell length; nonindices have already branched to named storage.
    if (ref.key_known || ref.numeric_key) {
        if (ref.key_known && ref.index == -1) array_length_write(c, ref, value, site);
        else array_index_write(c, ref, value);
    } else {
        MIR_label_t length = label(c), done = label(c);
        branch(c, MIR_BEQ, length, reg(c, ref.key), MIR_new_int_op(c->em.ctx, -1));
        array_index_write(c, ref, value); jump(c, done);
        put_label(c, length); array_length_write(c, ref, value, site); put_label(c, done);
    }
    if (!ref.name && !ref.deferred_name.reg) { put_label(c, done); return; }
    jump(c, done); put_label(c, object);
    if (ref.plan && ref.field) {
        MIR_label_t miss = label(c);
        if (field_write(c, ref, value, miss)) jump(c, done);
        put_label(c, miss);
    }
    bool native = c->program->receiver_abi && !is_boxed(value) && !value.number_present &&
        !(value.literal && value.range.state == 1 && !value.integer) &&
        (semantic(value) == K_NUMBER || semantic(value) == K_BOOL);
    // retain RHS nullability even when an arithmetic result remains boxed.
    MIR_reg_t stored = property_access(c, LMD_PROP_SET, ref.owner.reg,
        reference_name(c, ref), native ? 0 : box(c, value).reg, ref.spelling, false,
        native ? &value : NULL, k == K_OBJECT, k);
    check_error(c, stored); put_label(c, done);
}

static LmdValue iterator_value(LmdCompiler* c, MIR_reg_t record, MIR_reg_t active,
        MIR_label_t done, bool elision = false, bool asynchronous = false) {
    // an abrupt IteratorStep/IteratorValue marks this iterator done; enclosing iterators still close.
    move(c, active, integer(c, 0));
    if (!asynchronous) {
        MIR_reg_t value = em_call_2(&c->em, "mvp_lmd_iterator_step_read_value", MIR_T_I64,
            MIR_T_I64, reg(c, record), MIR_T_I64, integer(c, !elision), true);
        check_error(c, value);
        branch(c, MIR_BEQ, done, reg(c, value), integer(c, JS_ITER_DONE_SENTINEL));
        move(c, active, integer(c, 1));
        return stable_item(c, value);
    }
    MIR_reg_t result = em_call_1(&c->em, "js_async_iterator_step_result", MIR_T_I64,
        MIR_T_I64, reg(c, record), true);
    check_error(c, result); boxed(c, result);
    result = emit_await(c, result); check_error(c, result); boxed(c, result);
    MIR_reg_t finished = em_call_1(&c->em, "js_iterator_result_done", MIR_T_I64,
        MIR_T_I64, reg(c, result), true);
    check_error(c, finished); branch_truth(c, done, truth(c, boxed(c, finished)));
    LmdValue value = boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
    if (!elision) {
        MIR_reg_t yielded = property_access(c, LMD_PROP_GET, result, text(c, "value").reg);
        check_error(c, yielded); value = stable_item(c, yielded);
    }
    move(c, active, integer(c, 1)); return value;
}
static bool pattern_reference(LmdCompiler* c, AstNode* pattern, bool initialize, LmdReference* result) {
    AstNode* target = js_ast_pattern_reference_target(pattern);
    if (!target) return false;
    if (initialize) {
        LmdBinding* binding = target->node_type == AST_NODE_IDENT ?
            identifier_binding(c->program, (AstIdentNode*)target) : NULL;
        if (!binding || !binding->with_lookup) return false;
    }
    *result = reference(c, target, true, true); return true;
}
static void bind_pattern(LmdCompiler* c, AstNode* pattern, LmdValue value, bool initialize,
        const LmdReference* resolved = NULL) {
    if (pattern->node_type == AST_NODE_IDENT) {
        if (resolved) write_reference(c, *resolved, value, pattern);
        else if (!initialize && eval_reference_site(c->program, pattern))
            write_reference(c, eval_reference(c, (AstIdentNode*)pattern), value, pattern);
        else write_binding(c, identifier_binding(c->program, (AstIdentNode*)pattern), value, pattern, initialize);
        return;
    }
    AstNode* target = js_ast_parameter_pattern(pattern);
    AstNode* default_value = js_ast_parameter_default_value(pattern);
    if (default_value) {
        if (target->node_type == AST_NODE_ASSIGN_PATTERN) target = ((AstAssignNode*)target)->left;
        MIR_reg_t selected = em_new_reg(&c->em, "binding_default", MIR_T_I64);
        move(c, selected, reg(c, box(c, value).reg)); boxed(c, selected);
        MIR_label_t supplied = label(c);
        branch(c, MIR_BNE, supplied, reg(c, selected), integer(c, ITEM_JS_UNDEFINED));
        move(c, selected, reg(c, box(c, expression(c, default_value)).reg));
        if (target->node_type == AST_NODE_IDENT &&
                (default_value->node_type == AST_NODE_FUNC_EXPR || default_value->node_type == AST_NODE_ARROW_FUNC) &&
                !((AstFuncNode*)default_value)->name) {
            // NamedEvaluation applies only to a directly anonymous definition, not a sequence/call result.
            MIR_reg_t named = em_call_4(&c->em, "mvp_lmd_named_set", MIR_T_I64,
                MIR_T_I64, reg(c, selected), MIR_T_P, relocated(c, (uint64_t)"name"),
                MIR_T_I64, relocated(c, s2it(((AstIdentNode*)target)->name)),
                MIR_T_I64, integer(c, JSPD_NON_ENUMERABLE | JSPD_NON_WRITABLE), true);
            check_error(c, named);
        }
        put_label(c, supplied);
        bind_pattern(c, target, stable_item(c, selected), initialize, resolved); return;
    }
    if (target != pattern) { bind_pattern(c, target, value, initialize, resolved); return; }
    if (pattern->node_type == AST_NODE_ARRAY_PATTERN || pattern->node_type == AST_NODE_ARRAY) {
        LmdValue owner = box(c, value);
        MIR_reg_t record = em_call_2(&c->em, "mvp_lmd_iterator_get", MIR_T_I64,
            MIR_T_P, reg(c, c->unit), MIR_T_I64, reg(c, owner.reg), true);
        check_error(c, record); boxed(c, record);
        MIR_reg_t active = constant(c, 1);
        LmdControl control = {c->control, NULL, NULL, NULL, 0, NULL, owner.reg, active, record};
        c->control = &control;
        for (AstNode* element = ((AstArrayNode*)pattern)->item; element; element = element->next) {
            bool rest = element->node_type == AST_NODE_REST_ELEMENT || element->node_type == AST_NODE_SPREAD;
            AstNode* target = rest ? ((AstSpreadNode*)element)->argument : element;
            LmdReference ref = {};
            bool prepared = pattern_reference(c, target, initialize, &ref);
            MIR_label_t done = label(c);
            if (rest) {
                MIR_reg_t array = em_call_1(&c->em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64, integer(c, 0), true);
                check_error(c, array); LmdValue output = boxed(c, array, K_ARRAY);
                MIR_label_t next = label(c); put_label(c, next);
                branch_truth(c, done, active, false);
                LmdValue member = iterator_value(c, record, active, done);
                MIR_reg_t index = em_load_at(&c->em, array, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "rest_length");
                array_index_write(c, {NULL, output, index}, member, true);
                jump(c, next); put_label(c, done);
                bind_pattern(c, target, output, initialize, prepared ? &ref : NULL);
            } else {
                MIR_reg_t selected = constant(c, ITEM_JS_UNDEFINED); boxed(c, selected);
                branch_truth(c, done, active, false);
                LmdValue member = iterator_value(c, record, active, done, element->node_type == AST_NODE_NULL);
                move(c, selected, reg(c, member.reg)); put_label(c, done);
                if (element->node_type != AST_NODE_NULL)
                    bind_pattern(c, target, boxed(c, selected), initialize, prepared ? &ref : NULL);
            }
        }
        release_iterators(c, control.parent);
        if (control.error_label) {
            // successful destructuring must skip its exceptional cleanup landing pad.
            MIR_label_t done = label(c); jump(c, done);
            emit_iterator_error_pad(c, &control); put_label(c, done);
        }
        c->control = control.parent; return;
    }
    if (pattern->node_type == AST_NODE_MAP_PATTERN) {
        LmdValue owner = box(c, value);
        MIR_label_t valid = label(c);
        branch_truth(c, valid, nullish(c, owner), false); fail(c, LMD_MVP_TYPE, pattern); put_label(c, valid);
        AstNode* rest = NULL;
        for (AstNode* node = ((AstMapNode*)pattern)->properties; node; node = node->next)
            if (node->node_type == AST_NODE_REST_PROPERTY || node->node_type == AST_NODE_SPREAD) rest = node;
        LmdValue excluded = boxed(c, constant(c, ITEM_NULL), K_NULL);
        if (rest) {
            MIR_reg_t array = em_call_1(&c->em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64, integer(c, 0), true);
            check_error(c, array); excluded = boxed(c, array, K_ARRAY);
        }
        int index = 0;
        for (AstNode* node = ((AstMapNode*)pattern)->properties; node; node = node->next) {
            if (node == rest) continue;
            if (node->node_type != AST_NODE_PROPERTY) { mvp_lmd_program_diagnostic(c->program, node, "object binding member"); continue; }
            AstPropertyNode* property = (AstPropertyNode*)node;
            String* spelling = !property->computed && property->key->node_type == AST_NODE_IDENT ? ((AstIdentNode*)property->key)->name : NULL;
            LmdValue key = spelling ? boxed(c, relocated_constant(c, s2it(spelling)), K_STRING) : canonical_key(c, expression(c, property->key));
            if (rest) array_index_write(c, {NULL, excluded, constant(c, index++)}, key, true);
            LmdReference target = {};
            bool prepared = pattern_reference(c, property->value, initialize, &target);
            LmdReference ref = {NULL, owner, property_key(c, key), false, -2, key.reg}; ref.spelling = spelling;
            LmdValue member = read_reference(c, ref, node);
            bind_pattern(c, property->value, member, initialize, prepared ? &target : NULL);
        }
        if (rest) {
            AstNode* argument = ((AstSpreadNode*)rest)->argument;
            LmdReference ref = {};
            bool prepared = pattern_reference(c, argument, initialize, &ref);
            MIR_reg_t object = em_call_2(&c->em, "mvp_lmd_object_new", MIR_T_I64,
                MIR_T_P, relocated(c, (uint64_t)c->program->library->object_shape), MIR_T_I64, integer(c, 0), true);
            check_error(c, object); LmdValue output = boxed(c, object, K_OBJECT);
            MIR_reg_t copied = em_call_4(&c->em, "mvp_lmd_object_copy", MIR_T_I64,
                MIR_T_I64, reg(c, object), MIR_T_I64, reg(c, owner.reg), MIR_T_I64, integer(c, 0),
                MIR_T_I64, reg(c, excluded.reg), true);
            check_error(c, copied); bind_pattern(c, argument, output, initialize, prepared ? &ref : NULL);
        }
        return;
    }
    if (!initialize && (pattern->node_type == AST_NODE_MEMBER_EXPR || pattern->node_type == AST_NODE_INDEX_EXPR ||
            pattern->node_type == AST_NODE_CALL_EXPR)) {
        write_reference(c, resolved ? *resolved : reference(c, pattern, true), value, pattern); return;
    }
    mvp_lmd_program_diagnostic(c->program, pattern, "binding pattern outside MVP scope");
}
static String* named_evaluation_spelling(MvpLmdProgram* program, AstNode* value, int64_t* prefix) {
    *prefix = 0;
    AstNode* parent = ast_index_parent(&program->frontend->ast_index, value);
    if (parent && parent->node_type == AST_NODE_EXPORT && ((AstExportDeclNode*)parent)->is_default)
        return name_pool_create_len(program->frontend->name_pool, "default", 7);
    if (parent && parent->node_type == AST_NODE_PROPERTY) {
        auto* property = (AstPropertyNode*)parent;
        // a prototype setter evaluates its value without NamedEvaluation.
        if (js_ast_property_is_proto_setter(property)) return NULL;
        *prefix = property->is_getter ? 1 : property->is_setter ? 2 : 0;
        return property_spelling(property->key, property->computed);
    }
    if (parent && parent->node_type == AST_NODE_ASSIGN) {
        auto* assignment = (AstAssignNode*)parent;
        if (assignment->lhs_is_parenthesized || (assignment->op != OPERATOR_ASSIGN &&
                assignment->op != OPERATOR_JS_AND_ASSIGN &&
                assignment->op != OPERATOR_JS_OR_ASSIGN &&
                assignment->op != OPERATOR_JS_NULLISH_ASSIGN)) return NULL;
    }
    AstNode* target = parent && parent->node_type == AST_NODE_VARIABLE_DECLARATOR ? ((AstDeclaratorNode*)parent)->id :
        parent && (parent->node_type == AST_NODE_ASSIGN || parent->node_type == AST_NODE_ASSIGN_PATTERN) ? ((AstAssignNode*)parent)->left : NULL;
    return target && target->node_type == AST_NODE_IDENT ? ((AstIdentNode*)target)->name : NULL;
}
static MIR_reg_t named_evaluation_key(LmdCompiler* c, AstNode* value, int64_t* name_prefix = NULL) {
    if (name_prefix) *name_prefix = 0;
    AstNode* initializer = c->function->object_home && c->function->ast ?
        ast_index_parent(&c->program->frontend->ast_index, (AstNode*)c->function->ast) : NULL;
    if (initializer && initializer->node_type == AST_NODE_FIELD && ((AstClassFieldNode*)initializer)->value == value)
        return em_load_at(&c->em, c->arguments, 0, MIR_T_I64, "field_name");
    int64_t prefix = 0;
    String* name = named_evaluation_spelling(c->program, value, &prefix);
    if (name_prefix) *name_prefix = prefix;
    return name ? relocated_constant(c, s2it(name)) : 0;
}
static int function_capture_count(LmdFunction* f, bool home = false) {
    return (f->captures ? f->captures->length : 0) + f->lexical_receiver + home;
}
static LmdValue new_function(LmdCompiler* c, LmdFunction* f, MIR_reg_t class_owner = 0) {
    MIR_reg_t value = em_call_2(&c->em, "mvp_lmd_function_new", MIR_T_I64,
        MIR_T_I64, integer(c, f->id), MIR_T_P, reg(c, c->unit), true);
    check_error(c, value); LmdValue result = boxed(c, value, K_FUNCTION);
    int captures = function_capture_count(f);
    int count = function_capture_count(f, f->object_home || f->lexical_super || class_owner) + f->eval_capture;
    if (count > UINT8_MAX) { mvp_lmd_program_diagnostic(c->program, (AstNode*)f->ast, "closure capture limit"); return result; }
    if (count) {
        MIR_reg_t env = em_call_1(&c->em, "heap_calloc_closure_env", MIR_T_P,
            MIR_T_I64, integer(c, count * sizeof(Item)), true);
        MIR_label_t allocated = label(c); branch_truth(c, allocated, env);
        fail(c, LMD_MVP_MEMORY, NULL); put_label(c, allocated);
        // publish the shared precisely traced environment before any later allocation.
        em_store_at(&c->em, result.reg, offsetof(Function, closure_env), MIR_T_I64, env);
        em_store_at(&c->em, result.reg, offsetof(Function, closure_field_count), MIR_T_U8, constant(c, count));
        for (int i = 0; i < captures; i++) {
            MIR_reg_t cell = f->lexical_receiver && i == 0 ? c->receiver_cell :
                binding_cell(c, (LmdBinding*)f->captures->data[i - f->lexical_receiver]);
            em_call_void_4(&c->em, "owned_item_slot_store", MIR_T_P, reg(c, env),
                MIR_T_I64, integer(c, count), MIR_T_I64, integer(c, i), MIR_T_I64, reg(c, cell), true);
        }
        if (f->eval_capture)
            em_store_at(&c->em, env, (count - 1) * sizeof(Item), MIR_T_I64, c->eval_env);
        if (f->lexical_super) {
            // the enclosing method retains its home object; Lambda traces the ordinary closure edge.
            em_store_at(&c->em, env, captures * sizeof(Item), MIR_T_I64, c->self);
        } else if (class_owner) {
            MIR_reg_t home = em_load_at(&c->em, class_owner, LMD_CALLABLE_HOME_OFFSET, MIR_T_I64, "evaluated_class");
            MIR_reg_t retained = class_owner;
            if (f->object_home) {
                AstNode* parent = ast_index_parent(&c->program->frontend->ast_index, (AstNode*)f->ast);
                bool statics = parent->node_type == JS_AST_NODE_STATIC_BLOCK || ((AstClassFieldNode*)parent)->is_static;
                MIR_reg_t values = em_load_at(&c->em, home, LMD_CLASS_VALUES_OFFSET, MIR_T_I64, "class_values");
                retained = em_load_at(&c->em, values, (statics ? 2 : 1) * sizeof(Item), MIR_T_I64, "initializer_home");
            } else em_store_at(&c->em, result.reg, LMD_CALLABLE_HOME_OFFSET, MIR_T_I64, home);
            // the same Lambda closure environment retains the per-evaluation class owner/home.
            em_store_at(&c->em, env, captures * sizeof(Item), MIR_T_I64, retained);
        }
    }
    if (!f->ast->name && (c->function->object_home || c->program->source_module)) {
        int64_t prefix = 0;
        MIR_reg_t name = named_evaluation_key(c, (AstNode*)f->ast, &prefix);
        if (name) check_error(c, em_call_3(&c->em, "mvp_lmd_function_set_name", MIR_T_I64,
            MIR_T_I64, reg(c, result.reg), MIR_T_I64, reg(c, name), MIR_T_I64, integer(c, prefix), true));
    }
    return result;
}
static LmdValue* call_arguments(LmdCompiler* c, AstCallNode* n, bool boxed_args) {
    int count = ast_linked_node_count(n->arguments), i = 0;
    LmdValue* values = (LmdValue*)mem_calloc((size_t)count, sizeof(LmdValue), MEM_CAT_TEMP);
    for (AstNode* a = n->arguments; a; a = a->next) {
        LmdValue value = expression(c, a);
        values[i++] = boxed_args ? box(c, value) : value;
    }
    return values;
}
static void sequence_bounds(LmdCompiler* c, MIR_reg_t size, LmdValue* values, int count,
        MIR_reg_t* bounds) {
    MIR_reg_t length = to_number(c, {size, K_NUMBER, false, 0, true});
    for (int i = 0; i < 2; i++) {
        bounds[i] = em_new_reg(&c->em, "fill_bound", MIR_T_I64);
        move(c, bounds[i], i ? reg(c, size) : integer(c, 0));
        if (count <= i) continue;
        MIR_label_t done = label(c), nonnegative = label(c);
        if (i) branch(c, MIR_BEQ, done, reg(c, tag(c, values[i])), integer(c, LMD_TYPE_UNDEFINED));
        MIR_reg_t d = em_call_1(&c->em, "trunc", MIR_T_D, MIR_T_D,
            reg(c, to_number(c, values[i])), true);
        move(c, bounds[i], integer(c, 0));
        branch_truth(c, done, op(c, MIR_DEQ, reg(c, d), reg(c, d)), false);
        branch_truth(c, nonnegative, op(c, MIR_DLT, reg(c, d), MIR_new_double_op(c->em.ctx, 0)), false);
        move(c, d, reg(c, op(c, MIR_DADD, reg(c, d), reg(c, length), MIR_T_D)), true);
        put_label(c, nonnegative);
        branch_truth(c, done, op(c, MIR_DGT, reg(c, d), MIR_new_double_op(c->em.ctx, 0)), false);
        move(c, bounds[i], reg(c, size));
        branch_truth(c, done, op(c, MIR_DLT, reg(c, d), reg(c, length)), false);
        em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_D2I, reg(c, bounds[i]), reg(c, d)));
        put_label(c, done);
    }
}
static LmdValue array_fill_call(LmdCompiler* c, LmdValue owner, LmdValue* values, int count,
        unsigned lanes = 0, bool ordinary = false) {
    LmdValue absent = boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
    LmdValue value = count ? values[0] : absent;
    if (!ordinary && (semantic(value) != K_NUMBER || is_boxed(value))) value = {to_number(c, value), K_NUMBER};
    MIR_reg_t size = em_load_at(&c->em, owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "fill_length");
    MIR_reg_t bounds[2]; sequence_bounds(c, size, count ? values + 1 : NULL, count - 1, bounds);
    if (ordinary) {
        MIR_label_t loop = label(c), done = label(c);
        put_label(c, loop);
        branch(c, MIR_UBGE, done, reg(c, bounds[0]), reg(c, bounds[1]));
        // the method guard survives primitive bounds conversion and callback-free stores.
        LmdReference ref = {NULL, owner, bounds[0]}; ref.dense_storage = !c->program->property_callbacks;
        array_index_write(c, ref, value);
        move(c, bounds[0], reg(c, op(c, MIR_ADD, reg(c, bounds[0]), integer(c, 1)))); jump(c, loop);
        put_label(c, done); return owner;
    }
    // conversion and lane selection happen once, outside the fixed-storage fill loop.
    return typed_array_lanes(c, owner, bounds[0], &value, bounds[1], lanes);
}
static LmdValue object_construct(LmdCompiler* c, AstCallNode* n) {
    int count = ast_linked_node_count(n->arguments);
    LmdValue* values = call_arguments(c, n, true);
    MIR_reg_t result = em_new_reg(&c->em, "object_construct", MIR_T_I64);
    MIR_label_t allocate = label(c), done = label(c);
    if (count) {
        MIR_reg_t type = tag(c, values[0]);
        branch(c, MIR_BEQ, allocate, reg(c, type), integer(c, LMD_TYPE_NULL));
        branch(c, MIR_BEQ, allocate, reg(c, type), integer(c, LMD_TYPE_UNDEFINED));
        move(c, result, reg(c, values[0].reg));
        const TypeId kinds[] = {LMD_TYPE_MAP, LMD_TYPE_ARRAY, LMD_TYPE_ARRAY_NUM, LMD_TYPE_FUNC};
        for (TypeId kind : kinds) branch(c, MIR_BEQ, done, reg(c, type), integer(c, kind));
        MIR_reg_t boxed_value = em_call_2(&c->em, "mvp_lmd_box_primitive", MIR_T_I64,
            MIR_T_I64, reg(c, values[0].reg), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), true);
        check_error(c, boxed_value); move(c, result, reg(c, boxed_value)); jump(c, done);
    }
    put_label(c, allocate);
    move(c, result, reg(c, em_call_2(&c->em, "mvp_lmd_object_new", MIR_T_I64,
        MIR_T_P, relocated(c, (uint64_t)c->program->roots[0]), MIR_T_I64, integer(c, 0), true)));
    check_error(c, result); put_label(c, done);
    mem_free(values); return boxed(c, result, count ? K_ANY : K_OBJECT);
}
static LmdValue array_construct(LmdCompiler* c, AstCallNode* n) {
    int count = ast_linked_node_count(n->arguments);
    LmdValue* values = call_arguments(c, n, true);
    MIR_reg_t result = em_new_reg(&c->em, "constructed_array", MIR_T_I64);
    MIR_label_t elements = label(c), done = label(c);
    if (count == 1) {
        branch(c, MIR_BNE, elements, reg(c, tag(c, values[0])), integer(c, LMD_TYPE_FLOAT));
        MIR_label_t invalid = label(c), valid = label(c);
        MIR_reg_t length = integer_lane(c, to_number(c, values[0]), 0, UINT32_MAX, invalid, true);
        MIR_reg_t array = em_call_1(&c->em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64, reg(c, length), true);
        check_error(c, array); move(c, result, reg(c, array)); jump(c, valid);
        put_label(c, invalid); fail(c, LMD_MVP_RANGE, (AstNode*)n);
        put_label(c, valid); jump(c, done);
    }
    put_label(c, elements);
    MIR_reg_t empty = em_call_1(&c->em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64, integer(c, 0), true);
    check_error(c, empty); LmdValue owner = boxed(c, empty, K_ARRAY);
    // Array construction creates own data properties even when indexed prototype setters exist.
    for (int i = 0; i < count; i++) array_index_write(c, {NULL, owner, constant(c, i), true, i}, values[i], true);
    move(c, result, reg(c, owner.reg)); put_label(c, done);
    mem_free(values); return boxed(c, result, K_ARRAY);
}
static LmdValue iterable_source(LmdCompiler*, AstNode*, int&, MIR_reg_t&, bool* = NULL);
static LmdValue array_foreach_call(LmdCompiler* c, LmdValue owner, LmdValue* values, int count, int method);
static MIR_reg_t call_argument_span(LmdCompiler* c, LmdValue* values, int count) {
    MIR_reg_t span = 0;
    if (count) {
        if (count > c->argument_count) c->argument_count = count;
        span = em_deferred_root_span_base(&c->em, &c->argument_span, &c->argument_fixup);
        for (int i = 0; i < count; i++) em_store_at(&c->em, span, i * sizeof(Item), MIR_T_I64, box(c, values[i]).reg);
    }
    return span;
}
static MIR_reg_t sequence_method_runtime(LmdCompiler* c, LmdValue owner, int method,
        LmdValue* values, int count) {
    MIR_reg_t span = call_argument_span(c, values, count);
    const char* direct = NULL;
    switch (method) {
#define LMD_ARRAY_EDIT_NAME(id, token, name, arity) \
        case LMD_METHOD_##id: direct = "mvp_lmd_array_" #token; break;
        JS_ARRAY_EDITS(LMD_ARRAY_EDIT_NAME)
#undef LMD_ARRAY_EDIT_NAME
    }
    MIR_reg_t result = direct ? em_call_3(&c->em, direct, MIR_T_I64,
        MIR_T_I64, reg(c, owner.reg), MIR_T_P, span ? reg(c, span) : integer(c, 0),
        MIR_T_I64, integer(c, count), true) :
        em_call_4(&c->em, mvp_lmd_array_visit_method(method) ? "mvp_lmd_array_visit" : "mvp_lmd_array_edit", MIR_T_I64,
        MIR_T_I64, reg(c, owner.reg), MIR_T_P, span ? reg(c, span) : integer(c, 0),
        MIR_T_I64, integer(c, count), MIR_T_I64, integer(c, method), true);
    check_error(c, result);
    for (int i = 0; i < count; i++) em_store_at(&c->em, span, i * sizeof(Item), MIR_T_I64, constant(c, ITEM_JS_UNDEFINED));
    return result;
}
static LmdValue sequence_method_dense(LmdCompiler* c, LmdValue owner, int method,
        LmdValue* values, int count) {
    LmdValue absent = boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
    if (method >= LMD_METHOD_COPY_WITHIN && method <= LMD_METHOD_WITH)
        return boxed(c, sequence_method_runtime(c, owner, method, values, count), K_ARRAY);
    if ((method >= LMD_METHOD_EVERY && method <= LMD_METHOD_LAST_INDEX_OF) ||
            method == LMD_METHOD_FLAT_MAP || method == LMD_METHOD_FIND_LAST || method == LMD_METHOD_FIND_LAST_INDEX)
        return stable_item(c, sequence_method_runtime(c, owner, method, values, count));
    if (method == LMD_METHOD_CONCAT || method == LMD_METHOD_SPLICE || method == LMD_METHOD_UNSHIFT ||
            method == LMD_METHOD_SHIFT || method == LMD_METHOD_TO_REVERSED || method == LMD_METHOD_AT) {
        MIR_reg_t result = sequence_method_runtime(c, owner, method, values, count);
        return method == LMD_METHOD_SHIFT || method == LMD_METHOD_AT ? stable_item(c, result) :
            boxed(c, result, method == LMD_METHOD_UNSHIFT ? K_NUMBER : K_ARRAY);
    }
    bool split_protocol = method == LMD_METHOD_SPLIT && c->program->library &&
        (!c->program->library->regexp_protocol_unobserved || (count &&
            (!semantic(values[0]) || (semantic(values[0]) & ~(K_STRING | K_NUMBER | K_BOOL | K_NULL | K_UNDEFINED)))));
    if (method == LMD_METHOD_MATCH || method == LMD_METHOD_SEARCH || method == LMD_METHOD_REPLACE || method == LMD_METHOD_MATCH_ALL || split_protocol) {
        MIR_reg_t result = em_call_5(&c->em, "mvp_lmd_regexp_string_method", MIR_T_I64,
            MIR_T_P, relocated(c, (uint64_t)c->program->library), MIR_T_I64, reg(c, owner.reg),
            MIR_T_I64, reg(c, count ? box(c, values[0]).reg : absent.reg),
            MIR_T_I64, reg(c, count > 1 ? box(c, values[1]).reg : absent.reg),
            MIR_T_I64, integer(c, method == LMD_METHOD_MATCH_ALL ? 4 : split_protocol ? 3 : method == LMD_METHOD_SEARCH ? 2 : method == LMD_METHOD_REPLACE), true);
        check_error(c, result); return method == LMD_METHOD_REPLACE && c->program->library->regexp_protocol_unobserved
            ? boxed(c, result, K_STRING) : stable_item(c, result);
    }
    if (method == LMD_METHOD_LOWER) {
        MIR_reg_t result = em_call_1(&c->em, "fn_lower", MIR_T_I64, MIR_T_I64, reg(c, owner.reg), true);
        check_error(c, result); return boxed(c, result, K_STRING);
    }
    if (method == LMD_METHOD_BIGINT_STRING || method == LMD_METHOD_NUMBER_STRING) {
        MIR_reg_t radix = to_number(c, count ? values[0] : number(c, 10));
        if (count && (semantic(values[0]) & K_UNDEFINED)) {
            MIR_label_t supplied = label(c);
            branch(c, MIR_BNE, supplied, reg(c, tag(c, values[0])), integer(c, LMD_TYPE_UNDEFINED));
            move(c, radix, MIR_new_double_op(c->em.ctx, 10), true); put_label(c, supplied);
        }
        MIR_reg_t result = method == LMD_METHOD_BIGINT_STRING ?
            em_call_2(&c->em, "mvp_lmd_bigint_to_string", MIR_T_I64,
                MIR_T_I64, reg(c, box(c, owner).reg), MIR_T_D, reg(c, radix), true) :
            em_call_2(&c->em, "mvp_lmd_number_to_radix_string", MIR_T_I64,
                MIR_T_D, reg(c, to_number(c, owner)), MIR_T_D, reg(c, radix), true);
        check_error(c, result); return boxed(c, result, K_STRING);
    }
    if (method == LMD_METHOD_FILL) return array_fill_call(c, owner, values, count, 0, true);
    if (method == LMD_METHOD_ARRAY_STRING) {
        MIR_reg_t result = em_call_3(&c->em, "mvp_lmd_array_to_string", MIR_T_I64,
            MIR_T_I64, reg(c, owner.reg), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED),
            MIR_T_I64, integer(c, c->program->library_active), true);
        check_error(c, result); return boxed(c, result);
    }
    if (method == LMD_METHOD_FOREACH || method == LMD_METHOD_ARRAY_MAP ||
            method == LMD_METHOD_REDUCE || method == LMD_METHOD_SOME || method == LMD_METHOD_FILTER)
        return array_foreach_call(c, owner, values, count, method);
    if (method == LMD_METHOD_FLAT) {
        MIR_reg_t depth = to_number(c, number(c, 1));
        if (count) {
            MIR_label_t supplied = label(c);
            branch(c, MIR_BEQ, supplied, reg(c, tag(c, values[0])), integer(c, LMD_TYPE_UNDEFINED));
            move(c, depth, reg(c, to_number(c, values[0])), true); put_label(c, supplied);
        }
        MIR_reg_t result = em_call_4(&c->em, "mvp_lmd_array_flatten", MIR_T_I64,
            MIR_T_I64, reg(c, owner.reg), MIR_T_D, reg(c, depth), MIR_T_I64, integer(c, -1),
            MIR_T_P, integer(c, 0), true);
        check_error(c, result); return boxed(c, result, K_ARRAY);
    }
    if (method == LMD_METHOD_TO_FIXED) {
        MIR_reg_t result = em_call_2(&c->em, "mvp_lmd_number_to_fixed", MIR_T_I64,
            MIR_T_D, reg(c, to_number(c, owner)), MIR_T_D, reg(c, to_number(c, count ? values[0] : number(c, 0))), true);
        check_error(c, result); return boxed(c, result, K_STRING);
    }
    if (method == LMD_METHOD_REVERSE) {
        em_call_void_1(&c->em, "array_reverse_in_place", MIR_T_P, reg(c, owner.reg), true);
        return owner;
    }
    if (method == LMD_METHOD_SORT) {
        MIR_reg_t result = em_call_2(&c->em, "mvp_lmd_array_sort", MIR_T_I64,
            MIR_T_I64, reg(c, owner.reg), MIR_T_I64, reg(c, count ? box(c, values[0]).reg : absent.reg), true);
        check_error(c, result); return boxed(c, result, K_ARRAY);
    }
    if (method == LMD_METHOD_PAD_START) {
        MIR_reg_t result = em_call_4(&c->em, "mvp_lmd_string_pad", MIR_T_I64,
            MIR_T_I64, reg(c, owner.reg), MIR_T_D, reg(c, to_number(c, count ? values[0] : number(c, 0))),
            MIR_T_I64, reg(c, count > 1 ? box(c, values[1]).reg : absent.reg), MIR_T_I64, integer(c, 0), true);
        check_error(c, result); return boxed(c, result, K_STRING);
    }
    if ((method >= LMD_METHOD_SUBSTRING && method <= LMD_METHOD_UPPER) || method == LMD_METHOD_ENDS_WITH) {
        MIR_reg_t result;
        unsigned kind = K_STRING;
        if (method == LMD_METHOD_UPPER) {
            result = em_call_1(&c->em, "fn_upper", MIR_T_I64, MIR_T_I64, reg(c, owner.reg), true);
        } else if (method == LMD_METHOD_SUBSTRING || method == LMD_METHOD_STRING_SLICE) {
            MIR_reg_t first = to_number(c, count ? values[0] : number(c, 0));
            MIR_reg_t end = to_number(c, number(c, INFINITY));
            if (count > 1) {
                MIR_label_t missing = label(c);
                branch(c, MIR_BEQ, missing, reg(c, tag(c, values[1])), integer(c, LMD_TYPE_UNDEFINED));
                move(c, end, reg(c, to_number(c, values[1])), true); put_label(c, missing);
            }
            result = em_call_4(&c->em, "mvp_lmd_string_range", MIR_T_I64,
                MIR_T_I64, reg(c, owner.reg), MIR_T_D, reg(c, first), MIR_T_D, reg(c, end),
                MIR_T_I64, integer(c, method == LMD_METHOD_STRING_SLICE), true);
        } else if (method == LMD_METHOD_SPLIT) {
            MIR_reg_t separator = count ? box(c, values[0]).reg : absent.reg;
            if (count) {
                MIR_label_t missing = label(c);
                MIR_reg_t converted = constant(c, ITEM_JS_UNDEFINED);
                branch(c, MIR_BEQ, missing, reg(c, tag(c, values[0])), integer(c, LMD_TYPE_UNDEFINED));
                move(c, converted, reg(c, to_string(c, values[0]).reg)); put_label(c, missing);
                separator = converted;
            }
            MIR_reg_t limit = constant(c, UINT32_MAX);
            if (count > 1) {
                MIR_label_t missing = label(c);
                branch(c, MIR_BEQ, missing, reg(c, tag(c, values[1])), integer(c, LMD_TYPE_UNDEFINED));
                move(c, limit, reg(c, op(c, MIR_AND, reg(c, int32(c, values[1])), integer(c, UINT32_MAX))));
                put_label(c, missing);
            }
            result = em_call_3(&c->em, "mvp_lmd_string_split", MIR_T_I64,
                MIR_T_I64, reg(c, owner.reg), MIR_T_I64, reg(c, separator), MIR_T_I64, reg(c, limit), true);
            kind = K_ARRAY;
        } else {
            LmdValue needle = to_string(c, count ? values[0] : absent);
            LmdValue start = count > 1 ? values[1] : number(c, method == LMD_METHOD_ENDS_WITH ? INFINITY : 0);
            MIR_reg_t position = to_number(c, start);
            if (method == LMD_METHOD_ENDS_WITH && count > 1) {
                MIR_label_t supplied = label(c);
                branch(c, MIR_BNE, supplied, reg(c, tag(c, start)), integer(c, LMD_TYPE_UNDEFINED));
                move(c, position, MIR_new_double_op(c->em.ctx, INFINITY), true); put_label(c, supplied);
            }
            result = em_call_4(&c->em, "mvp_lmd_string_search", MIR_T_I64,
                MIR_T_I64, reg(c, owner.reg), MIR_T_I64, reg(c, needle.reg),
                MIR_T_D, reg(c, position),
                MIR_T_I64, integer(c, method == LMD_METHOD_ENDS_WITH ? 2 : method == LMD_METHOD_STARTS_WITH), true);
            bool predicate = method == LMD_METHOD_STARTS_WITH || method == LMD_METHOD_ENDS_WITH;
            return {result, predicate ? K_BOOL : K_NUMBER, false, 0, !predicate};
        }
        check_error(c, result); return boxed(c, result, kind);
    }
    if (method == LMD_METHOD_SLICE) {
        MIR_reg_t size = em_load_at(&c->em, owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "slice_length");
        MIR_reg_t bounds[2]; sequence_bounds(c, size, values, count, bounds);
        MIR_reg_t result = em_call_3(&c->em, "fn_slice", MIR_T_I64,
            MIR_T_I64, reg(c, owner.reg), MIR_T_I64, reg(c, box(c, {bounds[0], K_NUMBER, false, 0, true}).reg),
            MIR_T_I64, reg(c, box(c, {bounds[1], K_NUMBER, false, 0, true}).reg), true);
        check_error(c, result); return boxed(c, result, K_ARRAY);
    }
    if (method == LMD_METHOD_CHAR_AT || method == LMD_METHOD_CODE_AT) {
        LmdValue argument = count ? values[0] : number(c, 0);
        MIR_reg_t index = to_number(c, argument);
        MIR_reg_t code = 0;
        MIR_label_t slow = label(c), done = label(c);
        if (method == LMD_METHOD_CODE_AT) {
            code = to_number(c, number(c, NAN));
            MIR_reg_t string = payload(c, owner.reg);
            MIR_reg_t flags = em_load_at(&c->em, string, offsetof(String, flags), MIR_T_U8, "string_flags");
            branch_truth(c, slow, op(c, MIR_AND, reg(c, flags), integer(c, 1)), false);
            MIR_reg_t at = materialize_integer_operand(c, &argument) ? argument.reg :
                integer_lane(c, index, 0, UINT32_MAX, slow, false);
            MIR_reg_t bytes = em_load_at(&c->em, string, offsetof(String, len), MIR_T_U32, "string_bytes");
            branch(c, MIR_UBGE, done, reg(c, at), reg(c, bytes));
            MIR_reg_t address = op(c, MIR_ADD, reg(c, string), reg(c, at));
            MIR_reg_t unit = em_load_at(&c->em, address, offsetof(String, chars), MIR_T_U8, "code_unit");
            move(c, code, reg(c, to_number(c, {unit, K_NUMBER, false, 0, true})), true);
            jump(c, done); put_label(c, slow);
        }
        MIR_reg_t result = em_call_3(&c->em, "mvp_lmd_string_at", MIR_T_I64,
            MIR_T_I64, reg(c, owner.reg), MIR_T_D, reg(c, index),
            MIR_T_I64, integer(c, method == LMD_METHOD_CODE_AT ? LMD_STRING_CODE : LMD_STRING_CHAR), true);
        check_error(c, result);
        if (code) {
            move(c, code, reg(c, to_number(c, boxed(c, result, K_NUMBER))), true);
            put_label(c, done); return {code, K_NUMBER};
        }
        return boxed(c, result, K_STRING);
    }
    if (method == LMD_METHOD_REPEAT) {
        MIR_reg_t d = em_call_1(&c->em, "trunc", MIR_T_D, MIR_T_D,
            reg(c, to_number(c, count ? values[0] : number(c, 0))), true);
        MIR_label_t invalid = label(c), allocate = label(c), done = label(c);
        MIR_reg_t times = constant(c, 0);
        branch_truth(c, allocate, op(c, MIR_DEQ, reg(c, d), reg(c, d)), false);
        branch_truth(c, invalid, op(c, MIR_DGE, reg(c, d), MIR_new_double_op(c->em.ctx, 0)), false);
        branch_truth(c, invalid, op(c, MIR_DLT, reg(c, d), MIR_new_double_op(c->em.ctx, INFINITY)), false);
        MIR_reg_t source = payload(c, owner.reg);
        MIR_reg_t bytes = em_load_at(&c->em, source, offsetof(String, len), MIR_T_U32, "repeat_bytes");
        branch_truth(c, allocate, bytes, false);
        // enforce the shared allocator's representable size before converting an unbounded count.
        MIR_reg_t maximum = op(c, MIR_DDIV, MIR_new_double_op(c->em.ctx, INT_MAX - sizeof(String) - 1),
            reg(c, to_number(c, {bytes, K_NUMBER, false, 0, true})), MIR_T_D);
        branch_truth(c, invalid, op(c, MIR_DLE, reg(c, d), reg(c, maximum)), false);
        em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_D2I, reg(c, times), reg(c, d)));
        put_label(c, allocate);
        MIR_reg_t result = em_call_2(&c->em, "str_repeat", MIR_T_P,
            MIR_T_P, reg(c, payload(c, owner.reg)), MIR_T_I64, reg(c, times), true);
        MIR_label_t allocated = label(c); branch_truth(c, allocated, result);
        fail(c, LMD_MVP_MEMORY, NULL); put_label(c, allocated); jump(c, done);
        put_label(c, invalid); fail(c, LMD_MVP_RANGE, NULL); put_label(c, done);
        return boxed(c, op(c, MIR_OR, reg(c, result), integer(c, (uint64_t)LMD_TYPE_STRING << 56)), K_STRING);
    }
    MIR_reg_t size = em_load_at(&c->em, owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "sequence_length");
    if (method == LMD_METHOD_INCLUDES || method == LMD_METHOD_ARRAY_INDEX_OF) {
        bool includes = method == LMD_METHOD_INCLUDES;
        MIR_reg_t result = constant(c, includes ? 0 : -1), index = constant(c, 0);
        MIR_label_t start = label(c), found = label(c), next = label(c), done = label(c);
        // an empty search returns before even coercing its fromIndex argument.
        branch_truth(c, done, size, false);
        if (count > 1) {
            MIR_reg_t bounds[2]; sequence_bounds(c, size, values + 1, 1, bounds); index = bounds[0];
        }
        LmdValue sought = count ? values[0] : absent;
        put_label(c, start); branch(c, MIR_UBGE, done, reg(c, index), reg(c, size));
        if (!includes) branch(c, MIR_BEQ, next, reg(c, em_load_at(&c->em,
            em_array_element_address(&c->em, owner.reg, index, 8), 0, MIR_T_I64, "search_element")), integer(c, ITEM_JS_DELETED_SENTINEL));
        LmdReference ref = {NULL, owner, index}; ref.dense_storage = !c->program->property_callbacks;
        LmdValue current = array_read(c, ref);
        branch_truth(c, found, truth(c, binary_value(c, OPERATOR_JS_STRICT_EQ, current, sought)));
        // SameValueZero differs from strict equality only for NaN.
        if (includes) {
        MIR_reg_t nan = op(c, MIR_AND,
            reg(c, truth(c, binary_value(c, OPERATOR_JS_STRICT_NE, current, current))),
            reg(c, truth(c, binary_value(c, OPERATOR_JS_STRICT_NE, sought, sought))));
        branch_truth(c, found, nan);
        }
        put_label(c, next);
        move(c, index, reg(c, op(c, MIR_ADD, reg(c, index), integer(c, 1)))); jump(c, start);
        put_label(c, found); move(c, result, includes ? integer(c, 1) : reg(c, index)); put_label(c, done);
        return {result, includes ? K_BOOL : K_NUMBER, false, 0, !includes};
    }
    if (method == LMD_METHOD_PUSH) {
        MIR_label_t valid = label(c);
        branch(c, MIR_UBLE, valid, reg(c, size), integer(c, UINT32_MAX - (uint64_t)count));
        fail(c, LMD_MVP_RANGE, NULL); put_label(c, valid);
        for (int i = 0; i < count; i++) {
            LmdReference ref = {NULL, owner, op(c, MIR_ADD, reg(c, size), integer(c, i))};
            ref.dense_storage = !c->program->property_callbacks;
            array_index_write(c, ref, values[i]);
        }
        return {op(c, MIR_ADD, reg(c, size), integer(c, count)), K_NUMBER, false, 0, true};
    }
    if (method == LMD_METHOD_POP) {
        MIR_reg_t result = constant(c, ITEM_JS_UNDEFINED);
        MIR_label_t done = label(c); branch_truth(c, done, size, false);
        MIR_reg_t index = op(c, MIR_SUB, reg(c, size), integer(c, 1));
        // copy a tail-owned scalar before shrinking or clearing the source slot.
        LmdReference ref = {NULL, owner, index}; ref.dense_storage = !c->program->property_callbacks;
        move(c, result, reg(c, box(c, array_read(c, ref)).reg));
        em_store_at(&c->em, em_array_element_address(&c->em, owner.reg, index, 8), 0, MIR_T_I64, absent.reg);
        em_store_at(&c->em, owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, index);
        put_label(c, done); return boxed(c, result);
    }
    // primitive conversion stays in the existing MIR coercion path; fn_join2 receives strings only.
    MIR_reg_t separator = text(c, ",").reg;
    if (count) {
        MIR_label_t default_separator = label(c);
        branch(c, MIR_BEQ, default_separator, reg(c, tag(c, values[0])), integer(c, LMD_TYPE_UNDEFINED));
        move(c, separator, reg(c, to_string(c, values[0]).reg)); put_label(c, default_separator);
    }
    MIR_reg_t result = em_new_reg(&c->em, "joined", MIR_T_I64);
    MIR_reg_t scan = constant(c, 0);
    MIR_label_t inspect = label(c), convert = label(c), join = label(c), done = label(c);
    // a successful string-only scan needs no conversion allocation or user-code invocation.
    put_label(c, inspect); branch(c, MIR_UBGE, join, reg(c, scan), reg(c, size));
    MIR_reg_t part = em_load_at(&c->em,
        em_array_element_address(&c->em, owner.reg, scan, 8), 0, MIR_T_I64, "join_part");
    branch(c, MIR_BNE, convert, reg(c, op(c, MIR_URSH, reg(c, part), integer(c, 56))), integer(c, LMD_TYPE_STRING));
    move(c, scan, reg(c, op(c, MIR_ADD, reg(c, scan), integer(c, 1)))); jump(c, inspect);
    put_label(c, convert);
    // the shared converter snapshots length and owns the recursion guard before invoking elements.
    move(c, result, reg(c, em_call_3(&c->em, "mvp_lmd_array_to_string", MIR_T_I64,
        MIR_T_I64, reg(c, owner.reg), MIR_T_I64, reg(c, separator),
        MIR_T_I64, integer(c, c->program->library_active), true)));
    jump(c, done); put_label(c, join);
    move(c, result, reg(c, em_call_2(&c->em, "fn_join2", MIR_T_I64,
        MIR_T_I64, reg(c, owner.reg), MIR_T_I64, reg(c, separator), true)));
    put_label(c, done); check_error(c, result); return boxed(c, result, K_STRING);
}
static LmdValue sequence_method_call(LmdCompiler* c, LmdValue owner, int method,
        LmdValue* values, int count, bool dense_storage = false) {
    // these methods use the shared observable algorithm for both dense and sparse receivers.
    if (method >= LMD_METHOD_COPY_WITHIN && method <= LMD_METHOD_WITH)
        return sequence_method_dense(c, owner, method, values, count);
    int first = 0, end = 0;
    if (method == LMD_METHOD_JOIN || method == LMD_METHOD_FLAT) end = 1;
    else if (method == LMD_METHOD_FILL) { first = 1; end = 3; }
    else if (method == LMD_METHOD_SLICE) end = 2;
    else if (method == LMD_METHOD_INCLUDES || method == LMD_METHOD_ARRAY_INDEX_OF) { first = 1; end = 2; }
    for (int i = first; i < count && i < end; i++)
        if (semantic(values[i]) & (K_OBJECT | K_MAP | K_ARRAY | K_TYPED_ARRAY | K_FUNCTION)) {
            // argument coercion can resize or sparsify the receiver after a storage guard.
            return stable_item(c, sequence_method_runtime(c, owner, method, values, count));
        }
    if (dense_storage || c->program->excludes_sparse_arrays || mvp_lmd_method_owner(method) != LMD_TYPE_ARRAY || method == LMD_METHOD_CONCAT ||
            method == LMD_METHOD_SPLICE || method == LMD_METHOD_UNSHIFT || method == LMD_METHOD_SHIFT ||
            method == LMD_METHOD_TO_REVERSED || method == LMD_METHOD_AT)
        return sequence_method_dense(c, owner, method, values, count);
    MIR_label_t sparse = label(c), done = label(c);
    branch_sparse_array(c, sparse, owner.reg);
    LmdValue result = sequence_method_dense(c, owner, method, values, count);
    jump(c, done); put_label(c, sparse);
    MIR_reg_t observed = sequence_method_runtime(c, owner, method, values, count);
    bool floating = !is_boxed(result) && semantic(result) == K_NUMBER && !result.integer;
    move(c, result.reg, reg(c, is_boxed(result) ? stable_item(c, observed).reg :
        scalar_reg(c, boxed(c, observed), semantic(result), result.integer)), floating);
    put_label(c, done); return result;
}
// negative paths identify the receiver (-2) or a parameter (-3-index); -1 is failure.
static int numeric_region_path(MvpLmdProgram* p, LmdNumericRegion* region, AstNode* node, int depth = 0) {
    if (!node || depth > 16) return -1;
    if (node->node_type == AST_NODE_IDENT) {
        AstIdentNode* id = (AstIdentNode*)node;
        if (named(id->name, "this")) return -2;
        LmdBinding* b = identifier_binding(p, id);
        if (!b || b->owner != region->function) return -1;
        int index = 0;
        for (AstNode* param = region->function->ast->params; param; param = param->next, index++)
            if (js_ast_parameter_binding_identifier(param)->entry == id->entry) return -3 - index;
        return b->writes == 1 && b->dominated
            ? numeric_region_path(p, region, b->initializer, depth + 1) : -1;
    }
    if (node->node_type != AST_NODE_MEMBER_EXPR) return -1;
    AstFieldNode* member = (AstFieldNode*)node;
    if (member->computed) return -1;
    int parent = numeric_region_path(p, region, member->object, depth + 1);
    if (parent == -1) return -1;
    if (parent >= 0) region->reads[parent].kind = K_OBJECT;
    else if (parent <= -3) region->kinds[-3 - parent] = K_OBJECT;
    String* name = member_spelling(member);
    for (int i = 0; i < region->count; i++)
        if (region->reads[i].parent == parent && named(region->reads[i].name, name->chars)) return i;
    if (region->count == 16) return -1;
    int index = region->count++;
    region->reads[index] = {region, parent, name, K_NUMBER, index, NULL, object_shapes(p, member->object)};
    MvpLmdClass* home = region->function->home;
    if (parent == -2 && home && home->constructor_id >= 0) {
        LmdFunction* constructor = (LmdFunction*)p->functions->data[home->constructor_id];
        for (AstNode* n = ((AstBlockNode*)constructor->ast->body)->statements; n; n = n->next) {
            if (n->node_type != AST_NODE_EXPR_STMT) continue;
            AstNode* value = ((AstExprStmtNode*)n)->expression;
            if (value->node_type != AST_NODE_ASSIGN) continue;
            AstAssignNode* assign = (AstAssignNode*)value;
            if (assign->op != OPERATOR_ASSIGN || assign->left->node_type != AST_NODE_MEMBER_EXPR) continue;
            AstFieldNode* field = (AstFieldNode*)assign->left;
            if (field->computed || field->object->node_type != AST_NODE_IDENT ||
                    !named(((AstIdentNode*)field->object)->name, "this") || !named(member_spelling(field), name->chars)) continue;
            // initializer hints select a lane; the runtime storage guard still proves its type.
            if (kind(p, assign->right) == K_BOOL) region->reads[index].kind = K_BOOL;
        }
    }
    return index;
}
struct LmdInlineBudget { int nodes; bool allowed; MvpLmdProgram* program; LmdFunction* owner;
    bool statements; bool method; bool returns; LmdNumericRegion* region = NULL; bool recursive = false; unsigned calls = 0; };
struct LmdInlineBody { AstNode* value; AstNode* prefix; AstNode* end; bool early_returns; unsigned nodes; bool recursive; };
static void inline_budget(AstNode* node, void* opaque) {
    LmdInlineBudget* budget = (LmdInlineBudget*)opaque;
    if (!budget->allowed || ++budget->nodes > (budget->region ? 384 : budget->statements ? 64 : 24)) {
        budget->allowed = false; return;
    }
    if (budget->region) {
        if (node->node_type == AST_NODE_BINARY || node->node_type == AST_NODE_UNARY ||
                node->node_type == AST_NODE_IF_EXPR || node->node_type == AST_NODE_CONDITIONAL_EXPR)
            budget->region->computes = true;
        switch (node->node_type) {
        case AST_NODE_IDENT: {
            AstIdentNode* id = (AstIdentNode*)node;
            if (named(id->name, "this")) break;
            LmdBinding* b = identifier_binding(budget->program, id);
            if (!b || b->captured || (b->owner != budget->owner &&
                    (b->writes != 1 || (b->kinds & ~(K_NUMBER | K_BOOL)))))
                budget->allowed = false;
            break;
        }
        case AST_NODE_MEMBER_EXPR: {
            int path = numeric_region_path(budget->program, budget->region, node);
            if (path < 0 || budget->region->sites == 128) { budget->allowed = false; return; }
            int site = budget->region->sites++;
            budget->region->site_ids[site] = ast_index_find(&budget->program->frontend->ast_index, node);
            budget->region->site_reads[site] = path;
            // property identifiers are names, not variable reads.
            inline_budget(((AstFieldNode*)node)->object, budget); return;
        }
        case AST_NODE_CALL_EXPR: {
            AstCallNode* call = (AstCallNode*)node;
            if (!budget->region->calls || call->callee->node_type != AST_NODE_MEMBER_EXPR) {
                budget->allowed = false; return;
            }
            AstFieldNode* member = (AstFieldNode*)call->callee;
            String* name = member_spelling(member);
            if (member->computed || !name) { budget->allowed = false; return; }
            LmdFunction* target = NULL;
            for (int i = 1; i < budget->program->functions->length; i++) {
                LmdFunction* f = (LmdFunction*)budget->program->functions->data[i];
                if (f->home && !f->home->dynamic && f->numeric_region && !f->numeric_region->count &&
                        !(f->returns & ~(K_NUMBER | K_BOOL)) &&
                        named(property_spelling(((AstMethodNode*)f->ast)->key, ((AstMethodNode*)f->ast)->computed), name->chars)) {
                    target = f; break;
                }
            }
            int path = target ? numeric_region_path(budget->program, budget->region, call->callee) : -1;
            if (path < 0 || budget->region->sites == 128 ||
                    ast_linked_node_count(call->arguments) < target->numeric_region->parameters) {
                budget->allowed = false; return;
            }
            LmdRegionRead* read = &budget->region->reads[path];
            budget->region->computes = true;
            read->kind = K_FUNCTION; read->target = target;
            int site = budget->region->sites++;
            budget->region->site_ids[site] = ast_index_find(&budget->program->frontend->ast_index, node);
            budget->region->site_reads[site] = path;
            inline_budget(member->object, budget);
            for (AstNode* arg = call->arguments; arg; arg = arg->next) inline_budget(arg, budget);
            return;
        }
        case AST_NODE_NEW_EXPR: {
            AstCallNode* call = (AstCallNode*)node;
            LmdBinding* b = call->callee->node_type == AST_NODE_IDENT
                ? identifier_binding(budget->program, (AstIdentNode*)call->callee) : NULL;
            MvpLmdClass* cls = class_plan(budget->program, NULL, b);
            if (!cls || !cls->reusable_layout) {
                budget->allowed = false; return;
            }
            // a fresh, receiver-unobserving initializer cannot mutate preloaded inputs.
            // allocation remains at its original point with the ordinary precise safepoint.
            budget->region->allocates = true;
            for (AstNode* arg = call->arguments; arg; arg = arg->next) inline_budget(arg, budget);
            return;
        }
        case AST_NODE_LOOP:
            budget->region->loops = true;
            break;
        case AST_NODE_INDEX_EXPR:
        case AST_NODE_MAP: case AST_NODE_OBJECT_LITERAL: case AST_NODE_PROPERTY:
            budget->allowed = false; return;
        case AST_NODE_LITERAL:
            if (((AstLiteralNode*)node)->literal_type == AST_LITERAL_STRING) budget->allowed = false;
            break;
        case AST_NODE_ASSIGN: {
            AstNode* target = ((AstAssignNode*)node)->left;
            LmdBinding* b = target->node_type == AST_NODE_IDENT
                ? identifier_binding(budget->program, (AstIdentNode*)target) : NULL;
            if (!b || b->owner != budget->owner || b->entry->is_parameter || b->captured)
                budget->allowed = false;
            break;
        }
        case AST_NODE_UNARY:
            if (((AstUnaryNode*)node)->op == OPERATOR_JS_TYPEOF) budget->allowed = false;
            break;
        default: break;
        }
        if (!budget->allowed) return;
    }
    switch (node->node_type) {
    case AST_NODE_IDENT:
        if (named(((AstIdentNode*)node)->name, "super")) budget->allowed = false;
        break;
    case AST_NODE_LITERAL: case AST_NODE_BINARY:
    case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR: case AST_NODE_CONDITIONAL_EXPR:
        break;
    case AST_NODE_CALL_EXPR: {
        budget->calls++;
        bool self = direct_target(budget->program, (AstCallNode*)node) == budget->owner;
        budget->recursive |= self;
        if (!budget->method && (!budget->owner->native || !self)) budget->allowed = false;
        break;
    }
    case AST_NODE_RETURN_STAM:
        if ((!budget->method && !budget->owner->native) || !budget->statements) budget->allowed = false;
        budget->returns = true;
        break;
    case AST_NODE_MAP: case AST_NODE_OBJECT_LITERAL: case AST_NODE_PROPERTY:
        if (budget->statements) budget->allowed = false;
        break;
    case AST_NODE_BLOCK: case AST_NODE_VAR_STAM: case AST_NODE_VARIABLE_DECLARATOR:
    case AST_NODE_EXPR_STMT: case AST_NODE_LOOP: case AST_NODE_IF_EXPR: case AST_NODE_NULL:
        if (!budget->statements) budget->allowed = false;
        break;
    case AST_NODE_ASSIGN: {
        AstNode* target = ((AstAssignNode*)node)->left;
        LmdBinding* b = target->node_type == AST_NODE_IDENT
            ? identifier_binding(budget->program, (AstIdentNode*)target) : NULL;
        bool property = budget->method && (target->node_type == AST_NODE_MEMBER_EXPR ||
            target->node_type == AST_NODE_INDEX_EXPR);
        bool capture = budget->method && b && b->captured;
        if (!budget->statements || (!property && !capture && (!b || b->owner != budget->owner))) budget->allowed = false;
        break;
    }
    case AST_NODE_UNARY: {
        Operator op = ((AstUnaryNode*)node)->op;
        if (op == OPERATOR_JS_DELETE) budget->allowed = false;
        if (op == OPERATOR_JS_INCREMENT || op == OPERATOR_JS_DECREMENT) {
            AstNode* target = ((AstUnaryNode*)node)->operand;
            LmdBinding* b = target->node_type == AST_NODE_IDENT
                ? identifier_binding(budget->program, (AstIdentNode*)target) : NULL;
            if (!budget->statements || !b || b->owner != budget->owner) budget->allowed = false;
        }
        break;
    }
    default: budget->allowed = false; break;
    }
    if (budget->allowed) js_ast_visit_children(node, inline_budget, budget);
}
static void plan_numeric_region(MvpLmdProgram* p, LmdFunction* f, bool calls = false) {
    // the region's own effect proof and descriptor guards exclude callbacks; unrelated dynamic code does not.
    if (!p->receiver_abi || !f->ast || f->eval_environment || f->arguments_binding || f->complex_params || f->owns_captures || f->lexical_receiver ||
            f->receiver_captured || (f->captures && f->captures->length) ||
            (f->home && f->id == f->home->constructor_id) ||
            f->duplicate_params) return;
    LmdNumericRegion region = {}; region.function = f; region.calls = calls;
    bool narrows_number = false, numbers_possible = true;
    for (AstNode* param = f->ast->params; param; param = param->next) {
        LmdBinding* b = binding(p, js_ast_parameter_binding_identifier(param)->entry);
        if (region.parameters == 8 || !b || b->writes || b->captured) return;
        narrows_number |= b->kinds != K_NUMBER;
        numbers_possible &= (b->kinds & K_NUMBER) != 0;
        region.kinds[region.parameters++] = K_NUMBER;
    }
    int locals = 0;
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        if (b->owner == f && (b->external || b->captured || ++locals > 32 ||
                (!b->entry->is_parameter && !b->dominated))) return;
    }
    LmdInlineBudget budget = {0, true, p, f, true, true, false, &region};
    inline_budget(f->ast->body, &budget);
    // scalar loops mutate only unescaped locals. Keep property snapshots,
    // allocation and calls outside this proof until their loop effects are modeled.
    // without a reachable new Number fact, a second loop body only duplicates code.
    if (region.loops && (!narrows_number || !numbers_possible ||
            region.count || region.allocates || budget.calls || f->observes_receiver)) return;
    // inherited method paths need a source prototype proof before their inputs can be preloaded.
    for (int i = 0; i < region.count; i++) if (region.reads[i].target) return;
    // passthrough getters already have a packed load; another guarded version only adds code.
    if (!region.computes && !region.allocates) return;
    // already-native scalar bodies need no second version; retain small scalar methods for inlining.
    if (!budget.allowed || (!region.count && (f->direct_args || budget.nodes > 64))) return;
    region.nodes = budget.nodes;
    f->numeric_region = (LmdNumericRegion*)pool_alloc(p->frontend->pool, sizeof(region));
    if (!f->numeric_region) { mvp_lmd_program_diagnostic(p, (AstNode*)f->ast, "numeric region allocation"); return; }
    *f->numeric_region = region;
    for (int i = 0; i < region.count; i++) f->numeric_region->reads[i].region = f->numeric_region;
}
static void guard_numeric_region(LmdCompiler* c, LmdInlineFrame& frame, LmdValue* values,
        int count, MIR_label_t miss) {
    LmdNumericRegion* region = frame.region;
    for (int i = 0; i < region->parameters; i++) {
        if (i >= count) { jump(c, miss); return; }
        if (region->kinds[i] != K_NUMBER) continue;
        branch(c, MIR_BNE, miss, reg(c, tag(c, values[i])), integer(c, LMD_TYPE_FLOAT));
        values[i] = {to_number(c, semantic(values[i]) == K_NUMBER ? values[i] :
            boxed(c, values[i].reg, K_NUMBER)), K_NUMBER};
    }
    MIR_reg_t shapes[16] = {}, data_slots[16] = {};
    for (int i = 0; i < region->count; i++) {
        LmdRegionRead* read = &region->reads[i];
        MIR_reg_t owner = read->parent >= 0 ? frame.region_values[read->parent].reg :
            read->parent == -2 ? frame.receiver : box(c, values[-3 - read->parent]).reg;
        if (!owner) { jump(c, miss); return; }
        // the region excludes mutation and callbacks; shared lookup has no GC safepoints.
        for (int j = 0; j < i; j++) if (region->reads[j].parent == read->parent) {
            shapes[i] = shapes[j]; data_slots[i] = data_slots[j]; break;
        }
        if (!shapes[i]) {
            em_guard_container(&c->em, owner, LMD_TYPE_MAP, miss);
            branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, owner,
                LAMBDA_GC_OFF_CONTAINER_MAP_KIND, MIR_T_U8, "region_map_kind")), integer(c, MAP_KIND_PLAIN));
            shapes[i] = em_load_at(&c->em, owner, LAMBDA_GC_OFF_MAP_TYPE, MIR_T_I64, "region_shape");
            data_slots[i] = em_load_at(&c->em, owner, LAMBDA_GC_OFF_MAP_DATA, MIR_T_I64, "region_data");
        }
        MIR_reg_t field = own_data_field(c, owner, relocated_constant(c, s2it(read->name)), miss, shapes[i], &read->shapes, read->name);
        MIR_reg_t descriptor = field_storage(c, field, miss);
        MIR_reg_t offset = em_load_at(&c->em, field, offsetof(ShapeEntry, byte_offset), MIR_T_I64, "region_offset");
        MIR_reg_t slot = op(c, MIR_ADD, reg(c, data_slots[i]), reg(c, offset));
        if (read->kind == K_BOOL) {
            guard_field_domain(c, descriptor, LMD_TYPE_BOOL, miss);
            frame.region_values[i] = {em_load_at(&c->em, slot, 0, MIR_T_U8, "region_bool"), K_BOOL};
        } else if (read->kind == K_OBJECT) {
            branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, descriptor,
                offsetof(LaneStorageDesc, kind), MIR_T_U8, "region_storage")), integer(c, LANE_STORAGE_POINTER));
            guard_field_domain(c, descriptor, LMD_TYPE_MAP, miss);
            MIR_reg_t value = em_load_at(&c->em, slot, 0, MIR_T_I64, "region_object");
            em_guard_container(&c->em, value, LMD_TYPE_MAP, miss);
            frame.region_values[i] = boxed(c, value, K_OBJECT);
        } else {
            frame.region_values[i] = {native_number_field(c, data_slots[i], field, descriptor, miss), K_NUMBER};
        }
    }
}
static String* method_candidate_name(MvpLmdProgram* p, LmdFunction* function) {
    if (!function->ast) return NULL;
    if (function->home && !function->home->dynamic && function->ast->node_type == AST_NODE_METHOD) {
        AstMethodNode* method = (AstMethodNode*)function->ast;
        return property_spelling(method->key, method->computed);
    }
    if (function->home || function->ast->node_type != AST_NODE_FUNC_EXPR) return NULL;
    AstNode* parent = ast_index_parent(&p->frontend->ast_index, function->ast);
    if (!parent || parent->node_type != AST_NODE_PROPERTY) return NULL;
    AstPropertyNode* property = (AstPropertyNode*)parent;
    AstNode* literal = ast_index_parent(&p->frontend->ast_index, parent);
    if (!literal || (literal->node_type != AST_NODE_MAP && literal->node_type != AST_NODE_OBJECT_LITERAL)) return NULL;
    LmdObjectPlan* plan = object_plan(p, literal);
    return plan && plan->prototype_owner ? property_spelling(property->key, property->computed) : NULL;
}
static bool inline_body(LmdCompiler* c, LmdFunction* f, LmdInlineBody* body,
        bool guarded_method = false, bool constructor = false, bool numeric = false) {
    MvpLmdProgram* p = c->program;
    if (!f || f->eval_environment || f->arguments_binding || f->complex_params || (!f->closed_calls && !guarded_method) ||
            ast_linked_node_count(f->ast->params) > LAMBDA_MAX_FUNCTION_ARGS) return false;
    bool prototype_method = !f->home && method_candidate_name(p, f);
    if (f->observes_receiver && !f->home && !(guarded_method && prototype_method)) return false;
    if (guarded_method && (f->owns_captures || (!constructor && f->home && f->id == f->home->constructor_id))) return false;
    // bounded scalar/method inlining retains a real recursive edge and its stack guard (JC24).
    int depth = 0, recursive = f == c->function;
    for (LmdInlineFrame* frame = c->inlining; frame; frame = frame->parent) {
        recursive += frame->function == f;
        if (++depth >= 3) return false;
    }
    // generic callable guards do not prove a class method's layout or a scalar return ABI.
    if (recursive && ((!f->native && !(guarded_method && f->home)) || recursive > 1)) return false;
    // duplicate formals need the ordinary parameter installation order.
    if (f->duplicate_params) return false;
    int locals = 0;
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        if (b->owner == f && (b->external || ++locals > 32)) return false;
    }
    body->value = f->ast->body;
    numeric = numeric && f->numeric_region;
    LmdInlineBudget budget = {0, true, p, f, false, guarded_method, false};
    if (body->value->node_type == AST_NODE_BLOCK) {
        AstNode* first = ((AstBlockNode*)body->value)->statements;
        AstNode* last = first;
        while (last && last->next) last = last->next;
        bool returned = last && last->node_type == AST_NODE_RETURN_STAM;
        if (!returned && !guarded_method) return false;
        body->end = returned ? last : NULL;
        body->prefix = first == body->end ? NULL : first;
        budget.statements = body->prefix != NULL;
        if (!numeric) for (AstNode* node = body->prefix; node && node != body->end; node = node->next)
            inline_budget(node, &budget);
        body->early_returns = numeric ? body->prefix != NULL : budget.returns;
        body->value = returned ? ((AstReturnNode*)last)->value : NULL;
    }
    // the region proof already bounds pure arithmetic and fresh constructor allocations.
    if (numeric) { body->nodes = f->numeric_region->nodes; return true; }
    if (body->value) inline_budget(body->value, &budget);
    body->nodes = budget.nodes + 1;
    body->recursive = budget.recursive;
    // a single recursive edge stays bounded. Cloning a branching method
    // duplicates every nested dispatch guard during first-call generation.
    if (recursive && guarded_method && budget.calls > 1) return false;
    // early-return native expansion is for bounded recursion; loop bodies retain their ordinary call boundary.
    if (!guarded_method && body->early_returns && !body->recursive) return false;
    // constructor expansion also duplicates allocation and fallback entries; reserve their code budget.
    // prototype functions keep a small leaf expansion; wide call graphs retain ordinary activations.
    if (prototype_method &&
            (!repeated_execution(c) || budget.calls || budget.nodes > 24)) return false;
    return budget.allowed && (!constructor || budget.nodes <= MVP_LMD_INLINE_ALLOCATION_NODE_BUDGET);
}
// both direct calls and guarded methods use the same parameter, local and ownership rules.
static LmdValue inline_call_body(LmdCompiler* c, LmdInlineFrame& frame, const LmdInlineBody& body,
        AstNode* arguments, LmdValue* values, int count, MIR_label_t fallback, bool* guarded) {
    LmdFunction* f = frame.function;
    if (f->lexical_receiver && !frame.receiver_cell) {
        MIR_reg_t env = em_load_at(&c->em, frame.self, offsetof(Function, closure_env), MIR_T_I64, "inline_env");
        frame.receiver_cell = em_load_at(&c->em, env, 0, MIR_T_I64, "inline_receiver_cell");
        root_value(c, frame.receiver_cell, JIT_VALUE_BOXED_ITEM);
    }
    AstNode* actual = arguments;
    for (AstNode* formal = f->ast->params; formal; formal = formal->next) {
        int i = frame.count++;
        frame.bindings[i] = binding(c->program, js_ast_parameter_binding_identifier(formal)->entry);
        frame.slots[i].written = body.prefix != NULL;
        frame.slots[i].kinds = frame.region ? frame.region->kinds[i] : f->closed_calls || frame.bindings[i]->writes
            ? frame.bindings[i]->kinds : i < count ? semantic(values[i]) : K_UNDEFINED;
        frame.slots[i].range = frame.bindings[i]->range;
        frame.slots[i].integer = frame.slots[i].kinds == K_NUMBER && frame.slots[i].range.state == 1;
        scalar_field_write(c, &frame.slots[i], i < count ? values[i] :
            boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED));
        frame.plans[i] = actual ? value_plan(c, actual) : NULL;
        if (body.prefix && f->direct_args && frame.plans[i] && !frame.bindings[i]->writes &&
                !frame.plans[i]->scalar_binding) {
            em_guard_map_shape(&c->em, box(c, values[i]).reg, planned_shape(c, frame.plans[i]), fallback,
                semantic(values[i]) == K_OBJECT || semantic(values[i]) == K_MAP);
            *guarded = frame.guarded[i] = true;
        }
        if (actual) actual = actual->next;
    }
    int parameters = frame.count;
    if (body.prefix) {
        for (int i = 0; i < c->program->bindings->length; i++) {
            LmdBinding* local = (LmdBinding*)c->program->bindings->data[i];
            if (local->owner != f || local->entry->is_parameter) continue;
            int slot = frame.count++;
            frame.bindings[slot] = local; frame.slots[slot].written = true;
            frame.slots[slot].kinds = frame.region ? 0 : local->dominated ? local->seed_kinds : K_ANY;
        }
        // reuse the type solver inside the guard; its facts stay local to this inlined region.
        LmdTypes types = {c->program, true, NULL, &frame};
        while (types.changed) { types.changed = false; type_walk(f->ast->body, &types); }
        for (int i = parameters; i < frame.count; i++) if (!frame.slots[i].kinds) {
            frame.slots[i].kinds = K_ANY; types.changed = true;
        }
        while (types.changed) { types.changed = false; type_walk(f->ast->body, &types); }
        for (int i = parameters; i < frame.count; i++) {
            LmdBinding* local = frame.bindings[i];
            bool native = frame.slots[i].kinds == K_NUMBER || frame.slots[i].kinds == K_BOOL;
            // inlining retains the range proof even when the original callee used a float region.
            frame.slots[i].range = local->range;
            frame.slots[i].integer = frame.slots[i].kinds == K_NUMBER && local->range.state == 1;
            scalar_field_write(c, &frame.slots[i], native ? number(c, 0) :
                boxed(c, constant(c, local->entry->is_lexical ? ITEM_JS_TDZ : ITEM_JS_UNDEFINED)));
        }
    }
    if (body.early_returns) {
        frame.result_kind = (frame.region || f->native) && (f->returns == K_NUMBER || f->returns == K_BOOL)
            ? f->returns : K_ANY;
        frame.exit = label(c); frame.result = em_new_reg(&c->em, "inline_return",
            frame.result_kind == K_NUMBER ? MIR_T_D : MIR_T_I64);
    }
    bool caller_strict = c->strict;
    c->strict = f->home || f->ast->has_use_strict_directive || (f->ast->vars && f->ast->vars->strict);
    c->inlining = &frame;
    if (body.prefix) for (AstNode* node = body.prefix; node && node != body.end; node = node->next) statement(c, node);
    LmdValue result = expression(c, body.value);
    if (frame.exit) {
        bool native = frame.result_kind != K_ANY;
        move(c, frame.result, reg(c, native ? scalar_reg(c, result, frame.result_kind) : box(c, result).reg),
            frame.result_kind == K_NUMBER);
        put_label(c, frame.exit);
        result = native ? LmdValue{frame.result, frame.result_kind} : boxed(c, frame.result);
    }
    // preserve the callee's proven integer return lane even if a local uses f64.
    if (f->native && f->integer && !result.integer)
        result = {scalar_reg(c, result, K_NUMBER, true), K_NUMBER, false, 0, true, f->range};
    c->inlining = frame.parent; c->strict = caller_strict;
    return result;
}
struct LmdCallCapture { LmdValue callee; LmdValue* values; LmdFunction* direct = NULL;
    bool borrows_arguments = false; LmdValue receiver; LmdValue new_target; };
static LmdValue capture_member_callee(LmdCompiler* c, AstNode* member, AstNode* site,
        LmdReference* ref, bool intrinsic) {
    bool grouped = js_ast_has_optional_chain(member) && !js_ast_chain_continues(site, member);
    if (!grouped) {
        *ref = reference(c, member, true);
        return box(c, read_reference(c, *ref, site, intrinsic));
    }
    // grouping finishes the chain before arguments/substitutions and preserves a successful method receiver.
    MIR_reg_t callee = constant(c, ITEM_JS_UNDEFINED), receiver = constant(c, ITEM_JS_UNDEFINED);
    MIR_label_t previous = c->optional_exit, done = label(c); c->optional_exit = done;
    LmdReference method = reference(c, member, true);
    LmdValue value = box(c, read_reference(c, method, site, false));
    move(c, callee, reg(c, value.reg));
    move(c, receiver, reg(c, method.receiver ? method.receiver : method.owner.reg));
    put_label(c, done); c->optional_exit = previous;
    *ref = {}; ref->owner = boxed(c, receiver);
    return boxed(c, callee);
}
static bool synchronous_callback_consumer(MvpLmdProgram* p, LmdFunction* f, LmdBinding** parameter) {
    AstNode* formal = f->ast->params;
    if (!formal || formal->next || f->complex_params || f->arguments_binding || f->eval_environment ||
            f->ast->is_generator || f->ast->is_async) return false;
    LmdBinding* b = binding(p, js_ast_parameter_binding_identifier(formal)->entry);
    if (!b || b->writes || b->captured || b->external) return false;
    AstIndex* index = &p->frontend->ast_index;
    uint32_t count = 0, calls = 0;
    const AstNodeId* uses = ast_index_binding_uses(index,
        ast_index_find_binding_entry(index, b->entry), &count);
    for (uint32_t i = 0; i < count; i++) {
        AstNode* use = index->nodes[uses[i]];
        if (use == formal || use == (AstNode*)js_ast_parameter_binding_identifier(formal)) continue;
        AstNode* parent = ast_index_parent(index, use);
        if (!parent || parent->node_type != AST_NODE_CALL_EXPR) return false;
        AstCallNode* call = (AstCallNode*)parent;
        if (call->callee != use || call->optional || call->interp_has_spread_args ||
                index->owner_functions[uses[i]] != index->owner_functions[ast_index_find(index, f->ast)])
            return false;
        calls++;
    }
    *parameter = b;
    return calls != 0;
}
static LmdValue call(LmdCompiler* c, AstCallNode* n, LmdCallCapture* captured);
static bool inline_literal_callback(LmdCompiler* c, AstCallNode* n, LmdValue callee,
        const LmdReference& method, LmdValue* result) {
    AstNode* argument = n->arguments;
    if (c->inlining || !c->function->id || !method.spelling || !argument || argument->next ||
            argument->node_type != AST_NODE_ARROW_FUNC || n->interp_has_spread_args) return false;
    LmdFunction* callback = function(c->program, argument);
    if (!callback || callback->parent != c->function || callback->lexical_super ||
            callback->ast->is_async || callback->ast->is_generator ||
            (callback->lexical_receiver && !c->receiver_cell)) return false;
    LmdInlineBody callback_body = {};
    if (!inline_body(c, callback, &callback_body, true)) return false;
    LmdFunction* consumer = NULL;
    LmdBinding* parameter = NULL;
    LmdInlineBody body = {};
    for (int i = 1; i < c->program->functions->length; i++) {
        LmdFunction* candidate = (LmdFunction*)c->program->functions->data[i];
        if (!named(method_candidate_name(c->program, candidate), method.spelling->chars) ||
                !synchronous_callback_consumer(c->program, candidate, &parameter) ||
                !inline_body(c, candidate, &body, true)) continue;
        // one proved consumer per site; homonymous wrappers keep the ordinary miss path.
        consumer = candidate; break;
    }
    if (!consumer ||
            c->method_inline_nodes + body.nodes + callback_body.nodes > 768) return false;
    c->method_inline_nodes += body.nodes + callback_body.nodes;
    MIR_label_t slow = label(c), done = label(c);
    MIR_reg_t joined = em_new_reg(&c->em, "callback_consumer_result", MIR_T_I64);
    // the method Get precedes the literal argument. No argument effects are replayed
    // on a miss; only the unobservable, nonescaping callback allocation is deferred.
    branch(c, MIR_BNE, slow, reg(c, tag(c, callee)), integer(c, LMD_TYPE_FUNC));
    branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, callee.reg,
        offsetof(Function, entry_abi), MIR_T_U8, "callback_consumer_abi")), integer(c, FN_ENTRY_ABI_MVP_LMD));
    branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, callee.reg,
        offsetof(Function, ptr), MIR_T_I64, "callback_consumer_entry")), MIR_new_ref_op(c->em.ctx, consumer->forward));
    MvpLmdCallable marker = {};
    marker.requires_runtime_context = true;
    branch(c, MIR_BEQ, slow, reg(c, op(c, MIR_AND, reg(c, em_load_at(&c->em, callee.reg,
        offsetof(Function, flags), MIR_T_U32, "callback_consumer_flags")), integer(c, marker.flags))), integer(c, 0));
    branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, callee.reg,
        offsetof(Function, runtime_context), MIR_T_I64, "callback_consumer_context")), reg(c, c->em.frame.runtime));
    branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, callee.reg,
        (char*)&marker.program - (char*)&marker, MIR_T_I64, "callback_consumer_program")), reg(c, c->unit));
    MIR_reg_t receiver = method.receiver ? method.receiver : method.owner.reg;
    em_guard_container(&c->em, receiver, LMD_TYPE_MAP, slow);
    LmdInlineFrame frame = {}; frame.function = consumer; frame.self = callee.reg; frame.receiver = receiver;
    frame.callback_binding = parameter; frame.callback = callback; frame.callback_body = &callback_body;
    frame.callback_receiver_cell = c->receiver_cell;
    LmdValue placeholder = boxed(c, constant(c, ITEM_JS_UNDEFINED), K_FUNCTION);
    bool guarded = false;
    LmdValue inlined = inline_call_body(c, frame, body, NULL, &placeholder, 1, slow, &guarded);
    move(c, joined, reg(c, box(c, inlined).reg)); jump(c, done);
    put_label(c, slow);
    LmdValue materialized = new_function(c, callback);
    LmdCallCapture capture = {callee, &materialized, NULL, true}; capture.receiver = method.owner;
    if (method.receiver) capture.receiver = boxed(c, method.receiver);
    move(c, joined, reg(c, box(c, call(c, n, &capture)).reg));
    put_label(c, done); *result = boxed(c, joined); return true;
}
// D7.4.1: consult live own data slots only. An accessor or a lexical
// shadow must take the ordinary ResolveBinding/Get path before arguments.
static int64_t guard_math_call(MvpLmdProgram* program, Item name, int64_t slot) {
    MvpLmdProgram* realm = mvp_lmd_program_realm(program);
    MvpLmdLibraryState* library = mvp_lmd_program_library();
    if (!realm || !realm->global_receiver || !realm->slots || !library ||
            library != realm->library || !library->intrinsics_ready) return 0;
    JsGlobalEnvironment* environment = mvp_lmd_dynamic_global_environment(realm, false);
    if (environment && js_global_environment_find(environment, JS_GLOBAL_BINDING_LEXICAL, name) >= 0)
        return 0;
    Item global = realm->slots[realm->global_slot], math = ItemNull, method = ItemNull;
    const JsBuiltinMethodSpec* spec = js_builtin_method_at((int)slot);
    if (!spec || get_type_id(global) != LMD_TYPE_MAP ||
            (global.map->map_kind != MAP_KIND_PLAIN && global.map->map_kind != MAP_KIND_DESC) ||
            js_own_shape_slot_status(global, "Math", 4, &math, NULL) != JS_SHAPE_SLOT_DATA ||
            math.item != library->values[LMD_LIBRARY_MATH].item || get_type_id(math) != LMD_TYPE_MAP ||
            js_own_shape_slot_status(math, spec->name, spec->len, &method, NULL) != JS_SHAPE_SLOT_DATA ||
            get_type_id(method) != LMD_TYPE_FUNC) return 0;
    if (library->native_callable_values)
        return method.item == js_realm_intrinsic_slot(JS_REALM_SLOT_BUILTIN_FUNCTION_BASE, (int)slot)->item;
    return function_has_abi(method.function, FN_ENTRY_ABI_MVP_LMD) &&
        ((MvpLmdCallable*)method.function)->program == realm &&
        (void*)method.function->ptr == (void*)mvp_lmd_math_entry(spec->builtin_id);
}

static int guarded_math_operation(LmdCompiler* c, AstCallNode* call, int* slot) {
    if (!c->program->satellite_script || call->optional || call->interp_has_spread_args ||
            call->callee->node_type != AST_NODE_MEMBER_EXPR ||
            !call->arguments || !call->arguments->next || call->arguments->next->next) return -1;
    auto* field = (JsMemberNode*)call->callee;
    if (field->optional || field->computed || field->object->node_type != AST_NODE_IDENT) return -1;
    auto* owner = (AstIdentNode*)field->object;
    if (owner->entry || !named(owner->name, "Math")) return -1;
    String* key = member_spelling(field);
    if (!named(key, "min") && !named(key, "max")) return -1;
    const auto* spec = js_builtin_catalog_find(JS_BUILTIN_OWNER_MATH_METHOD, key->chars, key->len);
    if (!spec) return -1;
    *slot = (int)(spec - js_builtin_method_at(0));
    return math_operation_id(key);
}

static LmdValue call(LmdCompiler* c, AstCallNode* n, LmdCallCapture* captured = NULL) {
    if (!captured && c->program->direct_stdio &&
            (n->callee->node_type == AST_NODE_MEMBER_EXPR || n->callee->node_type == AST_NODE_INDEX_EXPR)) {
        auto* writer = (AstFieldNode*)n->callee;
        AstNode* receiver = writer->object;
        if (named(member_spelling(writer), "write") &&
                (receiver->node_type == AST_NODE_MEMBER_EXPR || receiver->node_type == AST_NODE_INDEX_EXPR)) {
            auto* stream = (AstFieldNode*)receiver;
            LmdBinding* owner = stream->object->node_type == AST_NODE_IDENT
                ? identifier_binding(c->program, (AstIdentNode*)stream->object) : NULL;
            String* name = member_spelling(stream);
            if (owner && owner->intrinsic == I_PROCESS && (named(name, "stdout") || named(name, "stderr"))) {
                // the closed-stream proof excludes observable callee changes and evaluates the argument once.
                LmdValue value = box(c, expression(c, n->arguments));
                MIR_reg_t result = em_call_1(&c->em, named(name, "stderr")
                    ? "js_process_stderr_write" : "js_process_stdout_write", MIR_T_I64,
                    MIR_T_I64, reg(c, value.reg), true);
                check_error(c, result);
                return stable_item(c, result);
            }
        }
    }
    if (!captured && c->inlining && n->callee->node_type == AST_NODE_IDENT) {
        LmdBinding* binding = identifier_binding(c->program, (AstIdentNode*)n->callee);
        for (LmdInlineFrame* consumer = c->inlining; consumer; consumer = consumer->parent) {
            if (consumer->callback_binding != binding || !consumer->callback) continue;
            LmdValue* values = call_arguments(c, n, false);
            LmdInlineFrame frame = {}; frame.parent = c->inlining; frame.function = consumer->callback;
            frame.receiver_cell = consumer->callback_receiver_cell;
            bool guarded = false; MIR_label_t done = label(c);
            LmdValue result = inline_call_body(c, frame, *consumer->callback_body, n->arguments,
                values, ast_linked_node_count(n->arguments), done, &guarded);
            put_label(c, done); mem_free(values); return result;
        }
    }
    // the TS language intrinsic shares its existing helper and respects source bindings.
    if (c->program->typescript && !captured && !n->optional &&
            n->callee->node_type == AST_NODE_IDENT) {
        AstIdentNode* name = (AstIdentNode*)n->callee;
        if (!name->entry && named(name->name, "type")) {
            LmdValue* arguments = call_arguments(c, n, false);
            LmdValue value = n->arguments ? box(c, arguments[0]) : boxed(c, constant(c, ITEM_NULL));
            MIR_reg_t result = em_call_1(&c->em, "ts_type_info", MIR_T_I64,
                MIR_T_I64, reg(c, value.reg), true);
            mem_free(arguments);
            check_error(c, result);
            return boxed(c, result, K_STRING);
        }
    }
    if (!captured && n->callee->node_type == AST_NODE_IDENT && !((AstIdentNode*)n->callee)->entry &&
            named(((AstIdentNode*)n->callee)->name, "import")) {
        LmdValue specifier = box(c, expression(c, n->arguments));
        MIR_reg_t result = em_call_3(&c->em, "mvp_lmd_dynamic_import", MIR_T_I64,
            MIR_T_P, reg(c, c->unit), MIR_T_I64, reg(c, specifier.reg), MIR_T_P,
            relocated(c, (uint64_t)c->program->frontend->reference), true);
        check_error(c, result);
        return stable_item(c, result);
    }
    if (!captured && n->callee->node_type == AST_NODE_IDENT && eval_reference_site(c->program, n->callee)) {
        LmdReference reference = eval_reference(c, (AstIdentNode*)n->callee);
        LmdValue callee = eval_reference_operation(c, reference.eval_reference, JS_INTERP_REFERENCE_GET);
        LmdValue receiver = eval_reference_operation(c, reference.eval_reference, JS_INTERP_REFERENCE_RECEIVER);
        if (n->optional) {
            branch(c, MIR_BEQ, c->optional_exit, reg(c, callee.reg), integer(c, ITEM_NULL));
            branch(c, MIR_BEQ, c->optional_exit, reg(c, callee.reg), integer(c, ITEM_JS_UNDEFINED));
        }
        AstArrayNode arguments = {}; arguments.node_type = AST_NODE_ARRAY;
        arguments.source_span = n->source_span; arguments.item = n->arguments;
        arguments.length = ast_linked_node_count(n->arguments);
        LmdValue values = expression(c, (AstNode*)&arguments);
        bool direct = !n->optional && named(((AstIdentNode*)n->callee)->name, "eval");
        MIR_label_t ordinary = direct ? label(c) : NULL, done = direct ? label(c) : NULL;
        MIR_reg_t result = em_new_reg(&c->em, "eval_call_result", MIR_T_I64);
        if (direct) {
            MIR_reg_t intrinsic = em_load_at(&c->em, module_slots(c), c->program->eval_slot * sizeof(Item), MIR_T_I64, "intrinsic_eval");
            branch(c, MIR_BNE, ordinary, reg(c, callee.reg), reg(c, intrinsic));
            LmdValue source = array_read(c, {NULL, values, constant(c, 0), true, 0});
            MIR_reg_t evaluated = em_call_3(&c->em, "mvp_lmd_dynamic_eval", MIR_T_I64,
                MIR_T_P, reg(c, c->unit), MIR_T_I64, reg(c, box(c, source).reg),
                MIR_T_P, reg(c, eval_caller(c)), true);
            check_error(c, evaluated); move(c, result, reg(c, evaluated)); jump(c, done);
            put_label(c, ordinary);
        }
        MIR_reg_t called = em_call_4(&c->em, "mvp_lmd_call_array", MIR_T_I64,
            MIR_T_I64, reg(c, callee.reg), MIR_T_I64, reg(c, receiver.reg),
            MIR_T_I64, reg(c, values.reg), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), true);
        check_error(c, called); move(c, result, reg(c, called));
        if (direct) put_label(c, done);
        return stable_item(c, result);
    }
    if (!captured && n->callee->node_type == AST_NODE_IDENT) {
        LmdBinding* binding = identifier_binding(c->program, (AstIdentNode*)n->callee);
        if (binding && binding->with_lookup) {
            LmdReference ref = with_reference(c, binding, n->callee);
            LmdValue callee = box(c, read_reference(c, ref, n->callee));
            if (n->optional) {
                branch(c, MIR_BEQ, c->optional_exit, reg(c, callee.reg), integer(c, ITEM_NULL));
                branch(c, MIR_BEQ, c->optional_exit, reg(c, callee.reg), integer(c, ITEM_JS_UNDEFINED));
            }
            LmdCallCapture resolved = {callee, n->interp_has_spread_args ? NULL : call_arguments(c, n, true)};
            resolved.receiver = boxed(c, ref.with_object);
            return call(c, n, &resolved);
        }
    }
    if (!captured && (c->function->home || c->function->lexical_super) && n->callee->node_type == AST_NODE_IDENT &&
            named(((AstIdentNode*)n->callee)->name, "super")) {
        LmdFunction* method = c->function;
        MIR_reg_t constructor = c->self;
        while (method->lexical_super) {
            int slot = function_capture_count(method);
            MIR_reg_t env = em_load_at(&c->em, constructor, offsetof(Function, closure_env), MIR_T_I64, "super_environment");
            constructor = em_load_at(&c->em, env, slot * sizeof(Item), MIR_T_I64, "super_constructor");
            root_value(c, constructor, JIT_VALUE_BOXED_ITEM);
            method = method->parent;
        }
        if (!method->home || method->id != method->home->constructor_id) {
            mvp_lmd_program_diagnostic(c->program, (AstNode*)n, "super call requires a derived constructor");
            return boxed(c, constant(c, ITEM_JS_UNDEFINED));
        }
        MIR_reg_t base = em_call_2(&c->em, "mvp_lmd_class_super", MIR_T_I64,
            MIR_T_I64, reg(c, constructor), MIR_T_I64, integer(c, 1), true);
        check_error(c, base);
        LmdCallCapture capture = {boxed(c, base, K_FUNCTION),
            n->interp_has_spread_args ? NULL : call_arguments(c, n, true)};
        capture.new_target = boxed(c, c->receiver_cell ? em_load_at(&c->em,
            em_array_element_address(&c->em, c->receiver_cell, constant(c, 1), 8), 0, MIR_T_I64, "super_new_target") : c->new_target);
        LmdValue result = call(c, n, &capture);
        MIR_reg_t receiver = c->receiver_cell ? em_load_at(&c->em,
            em_array_element_address(&c->em, c->receiver_cell, constant(c, 0), 8), 0, MIR_T_I64, "super_receiver") : c->receiver;
        MIR_label_t uninitialized = label(c);
        branch(c, MIR_BEQ, uninitialized, reg(c, receiver), integer(c, ITEM_JS_TDZ));
        fail(c, LMD_MVP_REFERENCE, (AstNode*)n); put_label(c, uninitialized);
        move(c, c->receiver, reg(c, result.reg));
        if (c->receiver_cell) array_index_write(c, {NULL, boxed(c, c->receiver_cell, K_ARRAY), constant(c, 0)}, result, true);
        if (method->home->has_instance_elements) {
            MIR_reg_t initialized = em_call_3(&c->em, "mvp_lmd_class_initialize_instance", MIR_T_I64,
                MIR_T_I64, reg(c, constructor), MIR_T_I64, reg(c, c->receiver), MIR_T_I64, integer(c, 0), true);
            check_error(c, initialized);
        }
        return result;
    }
    if (n->interp_has_spread_args && (!captured || !captured->values)) {
        bool member = !captured && (n->callee->node_type == AST_NODE_MEMBER_EXPR || n->callee->node_type == AST_NODE_INDEX_EXPR);
        LmdReference ref = {};
        LmdValue function = captured ? captured->callee : member ? capture_member_callee(c, n->callee, (AstNode*)n, &ref, false) : box(c, expression(c, n->callee));
        if (n->optional) {
            branch(c, MIR_BEQ, c->optional_exit, reg(c, function.reg), integer(c, ITEM_NULL));
            branch(c, MIR_BEQ, c->optional_exit, reg(c, function.reg), integer(c, ITEM_JS_UNDEFINED));
        }
        // Argument-list spread has the same ordered accumulation as an array literal.
        AstArrayNode arguments = {}; arguments.node_type = AST_NODE_ARRAY;
        arguments.source_span = n->source_span; arguments.item = n->arguments;
        arguments.length = ast_linked_node_count(n->arguments);
        LmdValue values = expression(c, (AstNode*)&arguments);
        MIR_reg_t result = em_call_4(&c->em, "mvp_lmd_call_array", MIR_T_I64,
            MIR_T_I64, reg(c, function.reg), MIR_T_I64, captured && captured->receiver.reg ? reg(c, captured->receiver.reg) :
                member ? reg(c, ref.receiver ? ref.receiver : ref.owner.reg) : integer(c, ITEM_JS_UNDEFINED),
            MIR_T_I64, reg(c, values.reg), MIR_T_I64, captured && captured->new_target.reg
                ? reg(c, captured->new_target.reg) : integer(c, ITEM_JS_UNDEFINED), true);
        check_error(c, result); return stable_item(c, result);
    }
    LmdBinding* intrinsic = !captured && n->callee->node_type == AST_NODE_IDENT
        ? identifier_binding(c->program, (AstIdentNode*)n->callee) : NULL;
    if (intrinsic && intrinsic->intrinsic == I_ARRAY) return array_construct(c, n);
    if (intrinsic && intrinsic->intrinsic == I_OBJECT) return object_construct(c, n);
    if (intrinsic && intrinsic->intrinsic == I_IS_NAN) {
        LmdValue* values = call_arguments(c, n, false);
        MIR_reg_t value = to_number(c, n->arguments ? values[0] : number(c, NAN));
        mem_free(values); return {op(c, MIR_DNE, reg(c, value), reg(c, value)), K_BOOL};
    }
    int parser = intrinsic && intrinsic->intrinsic == I_PARSE_INT ? 1 : 0;
    if (!captured && n->callee->node_type == AST_NODE_MEMBER_EXPR) {
        AstFieldNode* member = (AstFieldNode*)n->callee;
        LmdBinding* owner = member->object->node_type == AST_NODE_IDENT ? identifier_binding(c->program, (AstIdentNode*)member->object) : NULL;
        if (owner && owner->intrinsic == I_NUMBER)
            parser = named(member_spelling(member), "parseInt") ? 1 : named(member_spelling(member), "parseFloat") ? 2 : 0;
    }
    if (parser) {
        LmdValue* values = call_arguments(c, n, false);
        int count = ast_linked_node_count(n->arguments);
        LmdValue string = to_string(c, count ? values[0] : boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED));
        MIR_reg_t result = em_call_2(&c->em, parser == 1 ? "mvp_lmd_parse_integer" : "mvp_lmd_parse_number", MIR_T_D,
            MIR_T_P, reg(c, payload(c, string.reg)), MIR_T_I64,
            parser == 2 ? integer(c, 1) : count > 1 ? reg(c, int32(c, values[1])) : integer(c, 0), true);
        mem_free(values); return {result, K_NUMBER};
    }
    if (intrinsic && (intrinsic->intrinsic == I_STRING || intrinsic->intrinsic == I_NUMBER)) {
        LmdValue* values = call_arguments(c, n, false);
        bool string = intrinsic->intrinsic == I_STRING;
        if (!string && n->arguments && (semantic(values[0]) & (K_OBJECT | K_ARRAY | K_FUNCTION | K_TYPED_ARRAY))) {
            // Number permits a BigInt produced by ToPrimitive; implicit ToNumber does not.
            // preserve native numeric extraction before the observable conversion path.
            MIR_reg_t result = em_new_reg(&c->em, "explicit_number", MIR_T_D);
            LmdValue actual = box(c, values[0]);
            MIR_reg_t type = tag(c, actual);
            MIR_label_t numeric = label(c), done = label(c);
            branch(c, MIR_BEQ, numeric, reg(c, type), integer(c, LMD_TYPE_INT));
            branch(c, MIR_BEQ, numeric, reg(c, type), integer(c, LMD_TYPE_FLOAT));
            MIR_reg_t converted = em_call_2(&c->em, "mvp_lmd_primitive_to_number", MIR_T_I64,
                MIR_T_I64, reg(c, actual.reg), MIR_T_I64, integer(c, 1), true);
            check_error(c, converted);
            move(c, result, reg(c, to_number(c, boxed(c, converted, K_NUMBER))), true); jump(c, done);
            put_label(c, numeric); move(c, result, reg(c, cold_unbox(c, actual.reg)), true);
            put_label(c, done);
            mem_free(values); return {result, K_NUMBER};
        }
        if (!string && n->arguments && c->program->bigints && (semantic(values[0]) & K_BIGINT)) {
            // Number explicitly permits BigInt; implicit ToNumber and unary plus do not.
            MIR_reg_t result = em_new_reg(&c->em, "explicit_number", MIR_T_D);
            MIR_label_t ordinary = label(c), done = label(c);
            branch(c, MIR_BNE, ordinary, reg(c, tag(c, values[0])), integer(c, LMD_TYPE_DECIMAL));
            move(c, result, reg(c, em_call_1(&c->em, "bigint_to_double", MIR_T_D,
                MIR_T_I64, reg(c, box(c, values[0]).reg), true)), true); jump(c, done);
            put_label(c, ordinary); move(c, result, reg(c, to_number(c, values[0])), true);
            put_label(c, done); mem_free(values); return {result, K_NUMBER};
        }
        LmdValue result = string ? (n->arguments ? to_string(c, values[0], true) : text(c, ""))
            : n->arguments ? LmdValue{to_number(c, values[0]), K_NUMBER} : number(c, 0);
        mem_free(values); return result;
    }
    int math = captured ? -1 : math_operation(c->program, n);
    int math_slot = -1;
    if (!captured && math < 0) math = guarded_math_operation(c, n, &math_slot);
    if (math >= 0) {
        MIR_reg_t hit = 0, target = 0, receiver = 0;
        MIR_label_t slow = NULL;
        if (math_slot >= 0) {
            // capture the fallback receiver and callee before evaluating the shared argument list.
            String* name = ((AstIdentNode*)((JsMemberNode*)n->callee)->object)->name;
            hit = em_call_3(&c->em, "guard_math_call", MIR_T_I64, MIR_T_P, reg(c, c->unit),
                MIR_T_I64, reg(c, relocated_constant(c, s2it(name))), MIR_T_I64, integer(c, math_slot), true);
            MIR_label_t ready = label(c);
            target = constant(c, ITEM_JS_UNDEFINED); receiver = constant(c, ITEM_JS_UNDEFINED);
            branch_truth(c, ready, hit, true);
            LmdReference method = {};
            LmdValue callee = capture_member_callee(c, n->callee, (AstNode*)n, &method, false);
            move(c, target, reg(c, callee.reg)); move(c, receiver, reg(c, method.owner.reg));
            put_label(c, ready);
            root_value(c, target, JIT_VALUE_BOXED_ITEM); root_value(c, receiver, JIT_VALUE_BOXED_ITEM);
            slow = label(c);
        }
        LmdValue* values = call_arguments(c, n, false);
        if (slow) branch_truth(c, slow, hit, false);
        int count = ast_linked_node_count(n->arguments);
        const auto& operation = math_operations[math];
        MIR_reg_t result;
        if (operation.arity == 0) {
            MIR_reg_t state = op(c, MIR_ADD, reg(c, c->unit), integer(c, offsetof(MvpLmdProgram, random_state)));
            result = em_call_1(&c->em, "math_splitmix64", MIR_T_D, MIR_T_P, reg(c, state), true);
        } else if (operation.arity == 1) {
            MIR_reg_t argument = to_number(c, count ? values[0] : number(c, NAN));
            result = em_call_1(&c->em, operation.native, MIR_T_D, MIR_T_D, reg(c, argument), true);
            if (!strcmp(operation.name, "round")) {
                MIR_label_t rounded = label(c);
                branch_truth(c, rounded, op(c, MIR_DGE, reg(c, op(c, MIR_DSUB, reg(c, argument), reg(c, result), MIR_T_D)),
                    MIR_new_double_op(c->em.ctx, 0.5)), false);
                move(c, result, reg(c, op(c, MIR_DADD, reg(c, result), MIR_new_double_op(c->em.ctx, 1), MIR_T_D)), true);
                put_label(c, rounded);
                result = em_call_2(&c->em, "copysign", MIR_T_D, MIR_T_D, reg(c, result), MIR_T_D, reg(c, argument), true);
            }
        }
        else if (operation.binary_once) {
            MIR_reg_t left = to_number(c, count ? values[0] : number(c, NAN));
            MIR_reg_t right = to_number(c, count > 1 ? values[1] : number(c, NAN));
            result = em_call_2(&c->em, operation.native, MIR_T_D,
                MIR_T_D, reg(c, left), MIR_T_D, reg(c, right), true);
        } else {
            result = to_number(c, count ? values[0] : number(c, !strcmp(operation.name, "min") ? INFINITY : -INFINITY));
            for (int i = 1; i < count; i++) result = em_call_2(&c->em, operation.native, MIR_T_D,
                MIR_T_D, reg(c, result), MIR_T_D, reg(c, to_number(c, values[i])), true);
        }
        if (slow) {
            MIR_label_t done = label(c);
            MIR_reg_t joined = em_new_reg(&c->em, "guarded_math", MIR_T_I64);
            move(c, joined, reg(c, box(c, {result, K_NUMBER}).reg)); jump(c, done);
            put_label(c, slow);
            LmdCallCapture fallback = {boxed(c, target), values, NULL, true, boxed(c, receiver)};
            move(c, joined, reg(c, box(c, call(c, n, &fallback)).reg));
            put_label(c, done); mem_free(values); return boxed(c, joined);
        }
        mem_free(values); return {result, K_NUMBER};
    }
    bool member = !captured && ( n->callee->node_type == AST_NODE_MEMBER_EXPR || n->callee->node_type == AST_NODE_INDEX_EXPR);
    if (member) {
        AstFieldNode* field = (AstFieldNode*)n->callee;
        LmdBinding* builtin = field->object->node_type == AST_NODE_IDENT
            ? identifier_binding(c->program, (AstIdentNode*)field->object) : NULL;
        if (builtin && ((builtin->intrinsic == I_NUMBER && (named(member_spelling(field), "isNaN") || named(member_spelling(field), "isFinite"))) ||
                (!c->program->property_callbacks && builtin->intrinsic == I_ARRAY && named(member_spelling(field), "isArray")))) {
            LmdValue* values = call_arguments(c, n, false);
            LmdValue value = n->arguments ? values[0] : boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
            MIR_reg_t result = constant(c, 0);
            MIR_label_t done = label(c);
            if (builtin->intrinsic == I_ARRAY) move(c, result, reg(c, op(c, MIR_EQ,
                reg(c, tag(c, value)), integer(c, LMD_TYPE_ARRAY))));
            else {
                branch(c, MIR_BNE, done, reg(c, tag(c, value)), integer(c, LMD_TYPE_FLOAT));
                MIR_reg_t number = to_number(c, value);
                move(c, result, reg(c, named(member_spelling(field), "isFinite") ? op(c, MIR_AND,
                    reg(c, op(c, MIR_DLT, reg(c, number), MIR_new_double_op(c->em.ctx, INFINITY))),
                    reg(c, op(c, MIR_DGT, reg(c, number), MIR_new_double_op(c->em.ctx, -INFINITY)))) :
                    op(c, MIR_DNE, reg(c, number), reg(c, number))));
            }
            put_label(c, done); mem_free(values); return {result, K_BOOL};
        }
        if (builtin && builtin->intrinsic == I_STRING && (named(member_spelling(field), "fromCharCode") ||
                named(member_spelling(field), "fromCodePoint"))) {
            bool point = named(member_spelling(field), "fromCodePoint");
            LmdValue* values = call_arguments(c, n, false);
            int count = ast_linked_node_count(n->arguments);
            LmdValue result = text(c, "");
            for (int i = 0; i < count; i++) {
                MIR_reg_t unit = point ? to_number(c, values[i]) :
                    to_number(c, {op(c, MIR_AND, reg(c, int32(c, values[i])), integer(c, UINT16_MAX)), K_NUMBER, false, 0, true});
                MIR_reg_t character = em_call_3(&c->em, "mvp_lmd_string_at", MIR_T_I64,
                    MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), MIR_T_D,
                    reg(c, unit), MIR_T_I64, integer(c, point ? LMD_STRING_FROM_POINT : LMD_STRING_FROM_CODE), true);
                check_error(c, character); LmdValue part = boxed(c, character, K_STRING);
                if (!i) result = part;
                else {
                    MIR_reg_t joined = em_call_2(&c->em, "mvp_lmd_string_concat", MIR_T_I64,
                        MIR_T_I64, reg(c, result.reg), MIR_T_I64, reg(c, part.reg), true);
                    check_error(c, joined); result = boxed(c, joined, K_STRING);
                }
            }
            mem_free(values); return result;
        }
        if (!c->program->property_callbacks && builtin && builtin->intrinsic == 5 && !field->computed &&
                (named(member_spelling(field), "keys") || named(member_spelling(field), "values") ||
                 named(member_spelling(field), "entries") || named(member_spelling(field), "hasOwn"))) {
            String* key = ((AstIdentNode*)field->property)->name;
            int op = named(key, "keys") ? 0 : named(key, "values") ? 1 : named(key, "entries") ? 2 :
                named(key, "hasOwn") ? 3 : -1;
            LmdValue* values = call_arguments(c, n, true);
            int count = ast_linked_node_count(n->arguments);
            LmdValue owner = count ? values[0] : boxed(c, constant(c, ITEM_JS_UNDEFINED));
            MIR_reg_t result;
            if (semantic(owner) & ~(K_OBJECT | K_MAP | K_FUNCTION | K_ARRAY | K_TYPED_ARRAY)) {
                MIR_reg_t object = em_call_2(&c->em, "mvp_lmd_box_primitive", MIR_T_I64, MIR_T_I64, reg(c, owner.reg), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), true);
                check_error(c, object); owner = boxed(c, object, K_OBJECT);
            }
            if (op == 3) {
                LmdValue key = count > 1 ? values[1] : boxed(c, constant(c, ITEM_JS_UNDEFINED));
                LmdValue name = canonical_key(c, key);
                result = property_access(c, LMD_PROP_OWN, owner.reg, name.reg);
            } else if (op >= 0) result = property_access(c, LMD_PROP_KEYS + op, owner.reg);
            else { fail(c, LMD_MVP_CAPABILITY, (AstNode*)n); result = constant(c, ITEM_JS_UNDEFINED); }
            mem_free(values); check_error(c, result); return boxed(c, result, op == 3 ? K_BOOL : K_ARRAY);
        }
    }
    LmdBinding* b = !captured && n->callee->node_type == AST_NODE_IDENT
        ? identifier_binding(c->program, (AstIdentNode*)n->callee) : NULL;
    LmdFunction* direct = captured ? captured->direct : direct_target(c->program, n);
    LmdObjectPlan* returned = !captured && direct && direct->scalar_factory
        ? object_plan(c->program, (AstNode*)n) : NULL;
    LmdScalarFactoryPlan* factory = scalar_factory_plan(returned);
    if (factory && returned->scalar_binding) {
        LmdValue* values = call_arguments(c, n, false);
        LmdInlineFrame frame = {}; frame.parent = c->inlining; frame.function = direct;
        frame.scalar_return = returned;
        LmdInlineBody body = {factory->value};
        bool guarded = false; MIR_label_t done = label(c);
        LmdValue result = inline_call_body(c, frame, body, n->arguments, values,
            ast_linked_node_count(n->arguments), done, &guarded);
        put_label(c, done); mem_free(values); return result;
    }
    LmdInlineBody body = {};
    bool numeric_region = c->function->id && direct && direct->numeric_region &&
        direct->numeric_region->count >= 2 && direct->numeric_region->nodes >= 64 &&
        !direct->numeric_region->allocates &&
        ast_linked_node_count(n->arguments) <= LAMBDA_MAX_FUNCTION_ARGS;
    bool expand = !captured && inline_body(c, direct, &body, false, false, numeric_region);
    // bounded recursive bodies retain their scalar ABI when expanded outside a loop.
    if (body.prefix && !numeric_region && !(direct && direct->native && body.recursive) &&
            !enclosing_loop(c->program, (AstNode*)n, c->function, true)) expand = false;
    if (expand) {
        // snapshot all arguments, including extras, before substituting immutable parameter reads.
        LmdValue* values = call_arguments(c, n, false);
        int count = ast_linked_node_count(n->arguments);
        LmdInlineFrame frame = {}; frame.parent = c->inlining; frame.function = direct;
        MIR_label_t fallback = label(c), done = label(c);
        bool guarded = false;
        LmdValue region_values[LAMBDA_MAX_FUNCTION_ARGS];
        if (numeric_region) {
            memcpy(region_values, values, count * sizeof(LmdValue));
            frame.region = direct->numeric_region;
            guard_numeric_region(c, frame, region_values, count, fallback);
            guarded = true;
        }
        LmdValue result = inline_call_body(c, frame, body, n->arguments,
            numeric_region ? region_values : values, count, fallback, &guarded);
        if (guarded) {
            MIR_reg_t joined = em_new_reg(&c->em, "inline_result", MIR_T_I64);
            move(c, joined, reg(c, box(c, result).reg)); jump(c, done);
            put_label(c, fallback);
            // both branches use the original argument snapshots; the outer call owns their array.
            LmdCallCapture capture = {boxed(c, constant(c, ITEM_JS_UNDEFINED)), values, direct, true};
            move(c, joined, reg(c, box(c, call(c, n, &capture)).reg));
            put_label(c, done); result = boxed(c, joined);
        } else { put_label(c, fallback); put_label(c, done); }
        mem_free(values); return result;
    }
    bool native = direct && direct->native;
    bool direct_args = direct && direct->direct_args;
    bool cold_host_call = !direct && !captured && cold_host_operation(c);
    if (cold_host_call && member) {
        String* name = member_spelling((AstFieldNode*)n->callee);
        // an unmaterialized builtin token still needs its existing receiver dispatch.
        cold_host_call = name != NULL;
        for (int i = 0; cold_host_call && i < mvp_lmd_builtin_method_count; i++)
            if (named(name, mvp_lmd_builtin_methods[i].name)) cold_host_call = false;
    }
    // cold host calls and oversized open entries reuse the complete invocation;
    // repeated operations retain their native, sequence and guarded call heads.
    bool compact_call = c->program->receiver_abi && (cold_host_call ||
        (!direct && !captured && compact_property_dispatch(c) && c->program->primitives &&
            c->program->iterators && c->program->typed_storage));
    LmdReference method = {};
    LmdValue callee = captured ? captured->callee : member ? capture_member_callee(c, n->callee, (AstNode*)n, &method, !compact_call) : direct && (!b->observed || b->closed_global) ? boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED)
        : box(c, expression(c, n->callee, false, false, n->source_span.start_byte == n->callee->source_span.start_byte));
    if (n->optional && !direct) {
        branch(c, MIR_BEQ, c->optional_exit, reg(c, callee.reg), integer(c, ITEM_NULL));
        branch(c, MIR_BEQ, c->optional_exit, reg(c, callee.reg), integer(c, ITEM_JS_UNDEFINED));
    }
    LmdValue callback_result = {};
    if (!captured && member && inline_literal_callback(c, n, callee, method, &callback_result))
        return callback_result;
    int count = ast_linked_node_count(n->arguments);
    bool typed_fill = !compact_call && member && semantic(method.owner) == K_TYPED_ARRAY && method.key_known && method.index == -4;
    unsigned receiver = semantic(method.owner);
    int sequence_method = !compact_call && member && method.spelling && (receiver == K_ARRAY || receiver == K_STRING || receiver == K_NUMBER || receiver == K_BIGINT)
        ? mvp_lmd_builtin_method(method.spelling, receiver == K_ARRAY ? LMD_TYPE_ARRAY :
            receiver == K_STRING ? LMD_TYPE_STRING : receiver == K_BIGINT ? LMD_TYPE_DECIMAL : LMD_TYPE_FLOAT) : 0;
    if (sequence_method >= LMD_METHOD_STRING_CONCAT) sequence_method = 0;
    LmdRegionRead* region_call = member && c->inlining
        ? numeric_region_read(c->program, c->inlining->region, (AstNode*)n) : NULL;
    LmdInlineBody region_body = {};
    bool region_inline = region_call && region_call->target && count <= LAMBDA_MAX_FUNCTION_ARGS &&
        (region_call->target->returns == K_NUMBER || region_call->target->returns == K_BOOL) &&
        inline_body(c, region_call->target, &region_body, true);
    LmdValue* values = captured ? captured->values : call_arguments(c, n,
        !direct_args && !typed_fill && !sequence_method && !region_inline);
    if (region_inline) {
        // the enclosing pure region already guarded this captured method's identity.
        LmdFunction* target = region_call->target;
        LmdInlineFrame frame = {}; frame.parent = c->inlining; frame.function = target;
        frame.region = target->numeric_region; frame.self = callee.reg; frame.receiver = method.owner.reg;
        LmdValue guarded_values[LAMBDA_MAX_FUNCTION_ARGS];
        memcpy(guarded_values, values, count * sizeof(LmdValue));
        MIR_label_t slow = label(c), done = label(c);
        guard_numeric_region(c, frame, guarded_values, count, slow);
        bool guarded = false;
        LmdValue result = inline_call_body(c, frame, region_body, n->arguments, guarded_values, count, slow, &guarded);
        MIR_reg_t joined = em_new_reg(&c->em, "region_call_result", target->returns == K_NUMBER ? MIR_T_D : MIR_T_I64);
        move(c, joined, reg(c, scalar_reg(c, result, target->returns)), target->returns == K_NUMBER);
        jump(c, done); put_label(c, slow);
        for (int i = 0; i < count; i++) values[i] = box(c, values[i]);
        LmdCallCapture capture = {callee, values, NULL, true}; capture.receiver = method.owner;
        result = call(c, n, &capture);
        move(c, joined, reg(c, scalar_reg(c, boxed(c, result.reg, target->returns), target->returns)),
            target->returns == K_NUMBER);
        put_label(c, done); mem_free(values);
        return {joined, target->returns};
    }
    if (typed_fill) {
        LmdValue result = array_fill_call(c, method.owner, values, count, method.lanes);
        mem_free(values); return result;
    }
    if (sequence_method) {
        if (receiver == K_ARRAY ? !c->program->array_method_overrides : !c->program->primitive_method_overrides) {
            LmdValue result = sequence_method_call(c, method.owner, sequence_method, values, count, method.dense_storage);
            mem_free(values); return result;
        }
        MIR_label_t overridden = label(c), done = label(c);
        MIR_reg_t result = em_new_reg(&c->em, "array_method_result", MIR_T_I64);
        branch(c, MIR_BNE, overridden, reg(c, callee.reg), integer(c, mvp_lmd_method_token(sequence_method)));
        move(c, result, reg(c, box(c, sequence_method_call(c, method.owner, sequence_method, values, count, method.dense_storage)).reg));
        jump(c, done); put_label(c, overridden);
        for (int i = 0; i < count; i++) values[i] = box(c, values[i]);
        LmdCallCapture capture = {callee, values, NULL, true}; capture.receiver = method.owner;
        move(c, result, reg(c, box(c, call(c, n, &capture)).reg));
        put_label(c, done); mem_free(values); return boxed(c, result);
    }
    LmdFunction* callback = !direct && b && b->target && !b->target->home ? b->target : NULL;
    bool guarded_call = !compact_call && (member || callback);
    MIR_label_t builtin_call = member && !compact_call ? label(c) : NULL, call_done = guarded_call ? label(c) : NULL;
    MIR_reg_t member_result = guarded_call ? em_new_reg(&c->em, "method_result", MIR_T_I64) : 0;
    if (builtin_call) {
        MIR_label_t ordinary = label(c);
        branch(c, MIR_BEQ, ordinary, reg(c, callee.reg), integer(c, ITEM_JS_UNDEFINED));
        branch(c, MIR_BEQ, builtin_call,
            reg(c, op(c, MIR_URSH, reg(c, callee.reg), integer(c, 56))), integer(c, LMD_TYPE_UNDEFINED));
        put_label(c, ordinary);
    }
    int i = 0;
    MIR_reg_t target = 0;
    MIR_label_t exotic = !direct && !compact_call && c->program->property_callbacks ? label(c) : NULL;
    // canonical host dependencies can introduce native callees in a closed Script;
    // receiver ABI alone does not require this cold branch.
    MIR_label_t native_call = !direct && !compact_call && !exotic &&
        native_host_values(c) ? label(c) : NULL;
    if (!direct && !compact_call) {
        if (exotic) branch(c, MIR_BEQ, exotic, reg(c, tag(c, callee)), integer(c, LMD_TYPE_MAP));
        MIR_label_t valid = label(c);
        branch(c, MIR_BEQ, valid, reg(c, tag(c, callee)), integer(c, LMD_TYPE_FUNC));
        fail(c, LMD_MVP_TYPE, (AstNode*)n); put_label(c, valid);
        MIR_reg_t abi = em_load_at(&c->em, callee.reg, offsetof(Function, entry_abi), MIR_T_U8, "callable_abi");
        if (exotic || native_call) {
            // the complete miss validates native and unsupported ABIs before reading a callable tail.
            branch(c, MIR_BNE, exotic ? exotic : native_call, reg(c, abi), integer(c, FN_ENTRY_ABI_MVP_LMD));
        } else {
            valid = label(c);
            branch(c, MIR_BEQ, valid, reg(c, abi), integer(c, FN_ENTRY_ABI_MVP_LMD));
            fail(c, LMD_MVP_CAPABILITY, (AstNode*)n); put_label(c, valid);
        }
        target = em_load_at(&c->em, callee.reg, offsetof(Function, ptr), MIR_T_I64, "entry");
        // source-node budgets miss generic dispatch growth; bound newly started entry inlines by emitted cost.
        if (!compact_property_dispatch(c) && ((member && method.spelling) || callback)) {
            MvpLmdClass* predicted[4]; ShapeEntry* fields[4]; int predicted_count = 0;
            auto method_candidate = [&](LmdFunction* candidate) {
                if (!member || !named(method_candidate_name(c->program, candidate), method.spelling->chars)) return false;
                if (!predicted_count) return true;
                for (int i = 0; i < predicted_count; i++) if (candidate->home == predicted[i]) return true;
                return false;
            };
            int method_targets = 0;
            auto count_targets = [&]() {
                method_targets = 0;
                for (int fi = 0; fi < c->program->functions->length; fi++)
                    if (method_candidate((LmdFunction*)c->program->functions->data[fi])) method_targets++;
            };
            if (member) {
                count_targets();
                if (method_targets > 1) {
                    // keep the same source target set for property capture and guarded body expansion.
                    predicted_count = predicted_method_classes(c->program,
                        ((AstFieldNode*)n->callee)->object, method.spelling, predicted, fields);
                    if (predicted_count) count_targets();
                }
            }
            bool allocating_inlined = false;
            // without a narrow target set, speculative guards cost more than the ordinary call.
            for (int fi = 0; method_targets <= 4 && fi < c->program->functions->length; fi++) {
                LmdFunction* candidate = (LmdFunction*)c->program->functions->data[fi];
                if (candidate != callback && !method_candidate(candidate)) continue;
                LmdInlineBody body = {};
                // one allocating target per site; other classes keep the guarded call fallback.
                // also bound total caller expansion to three ordinary statement-body budgets.
                bool native_allocation = c->function->id && !c->function->home && candidate->numeric_region &&
                    candidate->numeric_region->allocates && !candidate->numeric_region->calls &&
                    !allocating_inlined && candidate->numeric_region->nodes <= 48 &&
                    c->allocating_inline_nodes + candidate->numeric_region->nodes <= 192;
                if (!inline_body(c, candidate, &body, true, false, native_allocation)) continue;
                // statement expansion must amortize its guards and extra live values in a loop.
                // scalar loops select their guarded body at entry. Preserve
                // prior ordinary inlining without duplicating both loop bodies.
                bool numeric_region = candidate->numeric_region && !candidate->numeric_region->loops;
                bool ordinary_inline = !body.prefix || enclosing_loop(c->program, (AstNode*)n,
                    c->inlining ? c->inlining->function : c->function, true);
                if (!numeric_region && !ordinary_inline) continue;
                // depth alone does not bound wide polymorphic method graphs; reserve both versions
                // before descending so nested expansion shares the caller's finite code budget.
                unsigned expansion = body.nodes * (numeric_region && ordinary_inline &&
                    !candidate->numeric_region->count ? 2 : 1);
                // a small source method can expand into thousands of registers
                // for dynamic properties. Stop adding guarded bodies at that point.
                if (c->method_inline_nodes + expansion > 768 ||
                        c->em.reg_counter >= MVP_LMD_COMPACT_REGISTER_BUDGET) continue;
                c->method_inline_nodes += expansion;
                if (native_allocation) {
                    c->allocating_inline_nodes += candidate->numeric_region->nodes;
                    allocating_inlined = true;
                }
                MIR_label_t other = label(c);
                // guard the captured callee, not its spelling: argument effects may replace the method.
                branch(c, MIR_BNE, other, reg(c, target), MIR_new_ref_op(c->em.ctx, candidate->forward));
                LmdInlineFrame frame = {}; frame.parent = c->inlining; frame.function = candidate;
                frame.self = callee.reg;
                frame.receiver = member ? (method.receiver ? method.receiver : method.owner.reg) : 0;
                if (!candidate->home && method_candidate_name(c->program, candidate)) {
                    // ordinary functions box primitive sloppy receivers and own their defining realm.
                    // restrict this expansion to an ordinary object in the current runtime/program.
                    if (!frame.receiver) { put_label(c, other); continue; }
                    em_guard_container(&c->em, frame.receiver, LMD_TYPE_MAP, other);
                    MvpLmdCallable marker = {};
                    branch(c, MIR_BNE, other, reg(c, em_load_at(&c->em, callee.reg,
                        offsetof(Function, runtime_context), MIR_T_I64, "inline_context")), reg(c, c->em.frame.runtime));
                    branch(c, MIR_BNE, other, reg(c, em_load_at(&c->em, callee.reg,
                        (char*)&marker.program - (char*)&marker, MIR_T_I64, "inline_program")), reg(c, c->unit));
                }
                LmdValue numeric_values[LAMBDA_MAX_FUNCTION_ARGS];
                LmdValue* inline_values = values;
                MIR_label_t generic_inline = numeric_region && ordinary_inline &&
                    !candidate->numeric_region->count ? label(c) : other;
                if (numeric_region && count <= LAMBDA_MAX_FUNCTION_ARGS) {
                    memcpy(numeric_values, values, count * sizeof(LmdValue));
                    frame.region = candidate->numeric_region;
                    guard_numeric_region(c, frame, numeric_values, count, generic_inline);
                    inline_values = numeric_values;
                }
                bool guarded = false;
                LmdValue inlined = inline_call_body(c, frame, body, n->arguments, inline_values, count, other, &guarded);
                move(c, member_result, reg(c, box(c, inlined).reg)); jump(c, call_done);
                if (generic_inline != other) {
                    put_label(c, generic_inline);
                    LmdInlineFrame fallback = {}; fallback.parent = frame.parent; fallback.function = candidate;
                    fallback.self = frame.self; fallback.receiver = frame.receiver;
                    // a failed lane guard must retain previously eligible generic inlining.
                    inlined = inline_call_body(c, fallback, body, n->arguments, values, count, other, &guarded);
                    move(c, member_result, reg(c, box(c, inlined).reg)); jump(c, call_done);
                }
                put_label(c, other);
            }
        }
    }
    if (exotic) put_label(c, exotic);
    MIR_reg_t span = direct_args ? 0 : call_argument_span(c, values, count);
    MIR_type_t types[LAMBDA_MAX_FUNCTION_ARGS] = {MIR_T_P, MIR_T_P, MIR_T_P, MIR_T_I64, MIR_T_I64};
    MIR_op_t args[LAMBDA_MAX_FUNCTION_ARGS] = {reg(c, c->em.frame.runtime), reg(c, c->unit), span ? reg(c, span) : integer(c, 0),
        integer(c, count), reg(c, callee.reg)};
    MirImportEntry* entry = direct_args ? &direct->entry : &c->program->entry;
    int nargs = direct_args ? direct->arity : c->program->receiver_abi ? 7 : 5;
    if (!direct_args && c->program->receiver_abi) {
        types[5] = types[6] = MIR_T_I64;
        args[5] = args[6] = integer(c, ITEM_JS_UNDEFINED);
    }
    AstNode* formal = direct_args ? direct->ast->params : NULL;
    if (direct_args) for (i = 2; i < nargs; i++, formal = formal->next) {
        types[i] = direct->signature[i].type;
        LmdBinding* parameter = binding(c->program,
            js_ast_parameter_binding_identifier(formal)->entry);
        LmdValue actual = i - 2 < count ? values[i - 2] : boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
        args[i] = reg(c, parameter->native ? scalar_reg(c, actual, parameter->kinds, parameter->integer)
            : box(c, actual).reg);
    }
    MIR_type_t result_type = native && direct->returns == K_NUMBER && !direct->integer ? MIR_T_D : MIR_T_I64;
    MIR_reg_t result = em_new_reg(&c->em, "call_result", result_type);
    bool pair = native && em_returns_result_pair(direct->return_abi.companion);
    MIR_reg_t companion = pair ? em_new_reg(&c->em, "call_error", MIR_T_I64) : 0;
    MIR_label_t invoked = NULL;
    if (c->program->receiver_abi && !direct) {
        MIR_op_t receiver = captured && captured->receiver.reg ? reg(c, captured->receiver.reg) :
            member ? reg(c, method.receiver ? method.receiver : method.owner.reg) : integer(c, ITEM_JS_UNDEFINED);
        MIR_label_t slow = label(c), fast = label(c);
        if (!compact_call) invoked = label(c);
        if (compact_call || (captured && captured->new_target.reg)) jump(c, slow);
        else {
            if (exotic) branch(c, MIR_BNE, slow, reg(c, tag(c, callee)), integer(c, LMD_TYPE_FUNC));
            // native functions can arrive through array slots or host callbacks;
            // only the MVP ABI permits reading the extended callable tail.
            if (exotic) branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, callee.reg,
                offsetof(Function, entry_abi), MIR_T_U8, "call_abi")), integer(c, FN_ENTRY_ABI_MVP_LMD));
            // the shared ABI tag alone does not prove the extended callable tail exists.
            MvpLmdCallable marker = {}; marker.requires_runtime_context = true;
            MIR_reg_t flags = em_load_at(&c->em, callee.reg, offsetof(Function, flags), MIR_T_U32, "call_flags");
            branch(c, MIR_BEQ, slow, reg(c, op(c, MIR_AND, reg(c, flags), integer(c, marker.flags))), integer(c, 0));
            branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, callee.reg,
                offsetof(Function, runtime_context), MIR_T_I64, "call_context")), reg(c, c->em.frame.runtime));
            branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, callee.reg,
                (char*)&marker.constructor - (char*)&marker, MIR_T_U8, "constructor")), integer(c, 0));
            args[1] = reg(c, em_load_at(&c->em, callee.reg,
                (char*)&marker.program - (char*)&marker, MIR_T_I64, "call_program"));
            // another source unit can introduce a different MVP intrinsic owner.
            // native ABI callees already branch to the complete invocation above.
            if (c->program->dynamic_source)
                branch(c, MIR_BNE, slow, args[1], reg(c, c->unit));
            args[5] = receiver;
            jump(c, fast);
        }
        if (native_call) {
            put_label(c, native_call);
            // native ingress skipped the ordinary call's argument stores;
            // reuse the captured operands and the prologue-owned root span.
            call_argument_span(c, values, count);
        }
        put_label(c, slow);
        MIR_reg_t constructed = em_call_5(&c->em, "mvp_lmd_class_invoke", MIR_T_I64,
            MIR_T_I64, reg(c, callee.reg), MIR_T_I64,
            receiver, MIR_T_P, span ? reg(c, span) : integer(c, 0), MIR_T_I64, integer(c, count),
            MIR_T_I64, captured && captured->new_target.reg ? reg(c, captured->new_target.reg)
                : integer(c, ITEM_JS_UNDEFINED), true);
        move(c, result, reg(c, constructed));
        if (!compact_call) { jump(c, invoked); put_label(c, fast); }
    }
    if (!compact_call) {
        em_before_resolved_call(&c->em, "mvp_lmd_entry", &entry->call, nargs, types, args);
        MIR_insn_t insn = mir_new_call_with_target(c->em.ctx, entry->proto,
            direct ? MIR_new_ref_op(c->em.ctx, direct->forward) : reg(c, target), result, nargs, args, companion);
        mir_append_emit_insn(c->em.ctx, c->em.func_item, insn);
        em_after_resolved_call(&c->em, "mvp_lmd_entry", &entry->call, insn, 0, result_type);
    }
    if (invoked) put_label(c, invoked);
    // consume the context companion before any safepoint or rooted store (D6.2.1).
    bool pending = !direct || fn_return_shape_may_be_pending(direct->return_abi.shape);
    if (!pair && (native || pending)) companion = em_load_at(&c->em, c->em.frame.runtime,
        offsetof(Context, mir_companion_slot), MIR_T_I64, "companion");
    if (native) {
        MIR_label_t ok = label(c);
        branch(c, MIR_BEQ, ok, reg(c, companion), integer(c, pair ? ITEM_NULL : 0));
        return_error(c, companion); put_label(c, ok);
        if (!captured || !captured->borrows_arguments) mem_free(values);
        return {result, direct->returns, false, 0, direct->integer, direct->range};
    }
    MIR_reg_t resolved = result;
    if (pending) {
        int home = em_scalar_home_new(&c->em);
        MIR_reg_t address = em_materialize_frame_ref(&c->em, em_scalar_home_ref(&c->em, home));
        resolved = em_resolve_pending_pair(&c->em, result, companion, address);
        em_scalar_home_bind(&c->em, home, resolved);
    }
    if (count && !direct_args) {
        MIR_reg_t absent = constant(c, ITEM_JS_UNDEFINED);
        for (i = 0; i < count; i++) em_store_at(&c->em, span, i * sizeof(Item), MIR_T_I64, absent);
    }
    check_error(c, resolved);
    if (builtin_call) {
        move(c, member_result, reg(c, resolved)); jump(c, call_done); put_label(c, builtin_call);
        if ((semantic(method.owner) & K_TYPED_ARRAY) && (!method.spelling || named(method.spelling, "fill"))) {
            MIR_label_t map_method = label(c);
            branch(c, MIR_BNE, map_method, reg(c, callee.reg), integer(c, mvp_lmd_method_token(9)));
            branch(c, MIR_BNE, map_method, reg(c, tag(c, method.owner)), integer(c, LMD_TYPE_ARRAY_NUM));
            move(c, member_result, reg(c, array_fill_call(c, method.owner, values, count).reg)); jump(c, call_done);
            put_label(c, map_method);
        }
        for (int operation = LMD_METHOD_FILL; operation < LMD_METHOD_COUNT; operation++) {
            // planned text methods resolve live prototype functions, never the compiler's callee-only token.
            if (c->program->primitives && operation >= LMD_METHOD_STRING_NORMALIZE && operation <= LMD_METHOD_REPLACE_ALL) continue;
            TypeId owner_type = mvp_lmd_method_owner(operation);
            unsigned owner_kind = owner_type == LMD_TYPE_FLOAT ? K_NUMBER : owner_type == LMD_TYPE_STRING ? K_STRING :
                owner_type == LMD_TYPE_DECIMAL ? K_BIGINT : K_ARRAY;
            if (owner_kind == K_BIGINT && !c->program->bigints) continue;
            if (!(semantic(method.owner) & owner_kind)) continue;
            if (method.spelling && mvp_lmd_builtin_method(method.spelling,
                    owner_type) != operation) continue;
            MIR_label_t next = label(c);
            branch(c, MIR_BNE, next, reg(c, callee.reg), integer(c, mvp_lmd_method_token(operation)));
            LmdValue owner = boxed(c, method.owner.reg, owner_kind);
            // an unproven receiver otherwise duplicates the full generic equality loop at every call site.
            bool generic_search = semantic(method.owner) != K_ARRAY &&
                (operation == LMD_METHOD_INCLUDES || operation == LMD_METHOD_ARRAY_INDEX_OF);
            MIR_reg_t builtin_result = generic_search
                ? sequence_method_runtime(c, owner, operation, values, count)
                : box(c, sequence_method_call(c, owner, operation, values, count)).reg;
            move(c, member_result, reg(c, builtin_result));
            jump(c, call_done); put_label(c, next);
        }
        MIR_reg_t absent = constant(c, ITEM_JS_UNDEFINED);
        MIR_reg_t result = 0;
        MIR_label_t map_done = NULL;
        int lookup = named(method.spelling, "get") ? 1 : named(method.spelling, "set") ? 2 :
            named(method.spelling, "has") ? 3 : 0;
        if (lookup) {
            result = em_new_reg(&c->em, "map_result", MIR_T_I64);
            MIR_label_t miss = label(c); map_done = label(c);
            branch(c, MIR_BNE, miss, reg(c, callee.reg), integer(c, mvp_lmd_method_token(lookup)));
            MIR_reg_t map = em_guard_container(&c->em, method.owner.reg, LMD_TYPE_MAP, miss);
            branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, map,
                LAMBDA_GC_OFF_CONTAINER_MAP_KIND, MIR_T_U8, "map_kind")), integer(c, MAP_KIND_ORDERED));
            MIR_reg_t entries = em_load_at(&c->em, map, offsetof(LambdaGcOrderedMapLayout, entries), MIR_T_I64, "ordered_entries");
            MIR_reg_t slot = op(c, MIR_SUB, reg(c, em_load_at(&c->em, map,
                offsetof(LambdaGcOrderedMapLayout, last_entry), MIR_T_I64, "last_entry")), integer(c, 1));
            branch(c, MIR_UBGE, miss, reg(c, slot), reg(c, em_load_at(&c->em, entries,
                LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "ordered_length")));
            MIR_reg_t row = em_array_element_address(&c->em, entries, slot, sizeof(Item));
            branch(c, MIR_BNE, miss, reg(c, em_load_at(&c->em, row, 3 * sizeof(Item), MIR_T_I64, "ordered_live")), integer(c, ITEM_TRUE));
            MIR_reg_t stored_key = em_load_at(&c->em, row, 0, MIR_T_I64, "ordered_key");
            MIR_reg_t key = count ? values[0].reg : absent;
            if (lookup == 2) {
                MIR_label_t matched = label(c);
                branch(c, MIR_BEQ, matched, reg(c, stored_key), reg(c, key));
                // byte-equal strings already match the canonical stored key; other spellings normalize on a miss.
                MIR_reg_t same = em_call_2(&c->em, "mvp_lmd_same_value_zero", MIR_T_I64,
                    MIR_T_I64, reg(c, stored_key), MIR_T_I64, reg(c, key), true);
                branch_truth(c, miss, same, false); put_label(c, matched);
            } else branch(c, MIR_BNE, miss, reg(c, stored_key), reg(c, key));
            if (lookup == 2) {
                // resolve the live ordinal after argument effects, then reuse owned Array stores for the private entry.
                LmdReference destination = {NULL, boxed(c, entries, K_ARRAY),
                    op(c, MIR_ADD, reg(c, slot), integer(c, 1))};
                array_index_write(c, destination, count > 1 ? values[1] : boxed(c, absent), true);
                move(c, result, reg(c, method.owner.reg));
            } else move(c, result, lookup == 3 ? integer(c, ITEM_TRUE) :
                reg(c, em_load_at(&c->em, row, sizeof(Item), MIR_T_I64, "ordered_value")));
            jump(c, map_done); put_label(c, miss);
        }
        MIR_reg_t fallback = em_call_4(&c->em, "mvp_lmd_map_call", MIR_T_I64,
            MIR_T_I64, reg(c, method.owner.reg), MIR_T_I64, reg(c, callee.reg),
            MIR_T_I64, reg(c, count ? values[0].reg : absent),
            MIR_T_I64, reg(c, count > 1 ? values[1].reg : absent), true);
        if (map_done) { move(c, result, reg(c, fallback)); put_label(c, map_done); }
        else result = fallback;
        check_error(c, result); move(c, member_result, reg(c, stable_item(c, result).reg));
        put_label(c, call_done); resolved = member_result;
    } else if (callback && !compact_call) {
        move(c, member_result, reg(c, resolved)); put_label(c, call_done); resolved = member_result;
    }
    if (!captured || !captured->borrows_arguments) mem_free(values);
    return boxed(c, resolved, direct ? direct->returns : K_ANY);
}
static LmdValue array_foreach_call(LmdCompiler* c, LmdValue owner, LmdValue* values, int count, int method) {
    bool map = method == LMD_METHOD_ARRAY_MAP, reduce = method == LMD_METHOD_REDUCE;
    bool some = method == LMD_METHOD_SOME, filter = method == LMD_METHOD_FILTER;
    LmdValue callback = count ? box(c, values[0]) : boxed(c, constant(c, ITEM_JS_UNDEFINED));
    MIR_label_t valid = label(c), start = label(c), next = label(c), done = label(c);
    branch(c, MIR_BEQ, valid, reg(c, tag(c, callback)), integer(c, LMD_TYPE_FUNC));
    fail(c, LMD_MVP_TYPE, NULL); put_label(c, valid);
    MIR_reg_t size = em_load_at(&c->em, owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "foreach_length");
    LmdValue output = {};
    if (reduce || some) output = boxed(c, constant(c, some ? ITEM_FALSE : ITEM_JS_UNDEFINED),
        some ? K_BOOL : K_ANY);
    MIR_reg_t initialized = reduce ? constant(c, count > 1) : 0;
    if (reduce && count > 1) move(c, output.reg, reg(c, box(c, values[1]).reg));
    if (map || filter) {
        MIR_reg_t created = em_call_1(&c->em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64, map ? reg(c, size) : integer(c, 0), true);
        check_error(c, created); output = boxed(c, created, K_ARRAY);
    }
    MIR_reg_t index = constant(c, 0);
    put_label(c, start); branch(c, MIR_UBGE, done, reg(c, index), reg(c, size));
    MIR_reg_t live_size = em_load_at(&c->em, owner.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "foreach_live_length");
    branch(c, MIR_UBGE, next, reg(c, index), reg(c, live_size));
    MIR_reg_t element = em_load_at(&c->em, em_array_element_address(&c->em, owner.reg, index, 8),
        0, MIR_T_I64, "foreach_element");
    branch(c, MIR_BEQ, next, reg(c, element), integer(c, ITEM_JS_DELETED_SENTINEL));
    LmdValue value = stable_item(c, element);
    if (reduce) {
        MIR_label_t ready = label(c); branch_truth(c, ready, initialized);
        move(c, output.reg, reg(c, value.reg)); move(c, initialized, integer(c, 1)); jump(c, next);
        put_label(c, ready);
    }
    LmdValue args[4]; int argument_count = 0;
    if (reduce) args[argument_count++] = output;
    args[argument_count++] = value;
    args[argument_count++] = box(c, {index, K_NUMBER, false, 0, true});
    args[argument_count++] = owner;
    AstCallNode invocation = {}; AstNode formals[4] = {};
    for (int i = 1; i < argument_count; i++) formals[i - 1].next = &formals[i];
    invocation.arguments = formals;
    LmdCallCapture capture = {callback, args, NULL, true};
    capture.receiver = !reduce && count > 1 ? box(c, values[1]) : boxed(c, constant(c, ITEM_JS_UNDEFINED));
    LmdValue mapped = call(c, &invocation, &capture);
    if (map) array_index_write(c, {NULL, output, index}, mapped, true);
    if (filter) {
        branch_truth(c, next, truth(c, mapped), false);
        MIR_reg_t at = em_load_at(&c->em, output.reg, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "filtered_length");
        array_index_write(c, {NULL, output, at}, value, true);
    }
    if (reduce) move(c, output.reg, reg(c, box(c, mapped).reg));
    if (some) {
        branch_truth(c, next, truth(c, mapped), false);
        move(c, output.reg, integer(c, ITEM_TRUE)); jump(c, done);
    }
    put_label(c, next);
    move(c, index, reg(c, op(c, MIR_ADD, reg(c, index), integer(c, 1)))); jump(c, start);
    put_label(c, done);
    if (reduce) {
        MIR_label_t valid = label(c); branch_truth(c, valid, initialized);
        fail(c, LMD_MVP_TYPE, NULL); put_label(c, valid);
    }
    // forEach has no loop-carried result; retain its constant undefined return and original lifetime.
    return output.reg ? output : boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
}
static LmdValue logical(LmdCompiler* c, Operator operation, AstNode* left, AstNode* right,
        bool assignment = false) {
    LmdReference ref = {};
    LmdValue value;
    if (assignment) { ref = reference(c, left); value = read_reference(c, ref, left); }
    else value = expression(c, left);
    bool numeric = kind(c->program, left, c->inlining) == K_NUMBER && kind(c->program, right, c->inlining) == K_NUMBER;
    MIR_reg_t result = em_new_reg(&c->em, "short_circuit", numeric ? MIR_T_D : MIR_T_I64);
    MIR_label_t done = label(c);
    move(c, result, reg(c, numeric ? to_number(c, value) : box(c, value).reg), numeric);
    bool is_and = operation == OPERATOR_AND || operation == OPERATOR_JS_AND_ASSIGN;
    bool is_null = operation == OPERATOR_JS_NULLISH_COALESCE || operation == OPERATOR_JS_NULLISH_ASSIGN;
    branch_truth(c, done, is_null ? nullish(c, value) : truth(c, value), !is_and && !is_null);
    LmdValue rhs = expression(c, right);
    if (assignment) write_reference(c, ref, rhs, left);
    move(c, result, reg(c, numeric ? to_number(c, rhs) : box(c, rhs).reg), numeric);
    put_label(c, done); return numeric ? LmdValue{result, K_NUMBER} : boxed(c, result);
}
// these operands cannot overwrite a scalar source or allocate on a successful evaluation.
static bool immediate_scalar_operand(LmdCompiler* c, AstNode* n, bool inert = false, int depth = 0) {
    if (!n || depth == 16) return false;
    if (n->node_type == AST_NODE_IDENT || n->node_type == AST_NODE_LITERAL) return true;
    // the broader proof is used only after excluding callbacks and non-Number domains;
    // borrowed scalar reads retain the narrower array-only proof below.
    if (inert && n->node_type == AST_NODE_BINARY) {
        AstBinaryNode* binary = (AstBinaryNode*)n;
        return immediate_scalar_operand(c, binary->left, true, depth + 1) &&
            immediate_scalar_operand(c, binary->right, true, depth + 1);
    }
    if (inert && n->node_type == AST_NODE_UNARY) {
        AstUnaryNode* unary = (AstUnaryNode*)n;
        return (unary->op == OPERATOR_POS || unary->op == OPERATOR_NEG || unary->op == OPERATOR_NOT ||
            unary->op == OPERATOR_JS_BIT_NOT) && immediate_scalar_operand(c, unary->operand, true, depth + 1);
    }
    if (n->node_type != AST_NODE_MEMBER_EXPR && n->node_type != AST_NODE_INDEX_EXPR) return false;
    AstFieldNode* field = (AstFieldNode*)n;
    if (inert) return immediate_scalar_operand(c, field->object, true, depth + 1) &&
        (!field->computed || immediate_scalar_operand(c, field->property, true, depth + 1));
    if (field->object->node_type != AST_NODE_IDENT) return false;
    LmdBinding* owner = identifier_binding(c->program, (AstIdentNode*)field->object);
    // intrinsic receivers have no lexical NameEntry and cannot prove an array read.
    if (!owner || !owner->entry || (!owner->entry->is_parameter && !owner->dominated) ||
            kind(c->program, field->object, c->inlining) != K_ARRAY) return false;
    if (!field->computed || field->property->node_type == AST_NODE_LITERAL) return true;
    if (field->property->node_type != AST_NODE_IDENT) return false;
    unsigned key = kind(c->program, field->property, c->inlining);
    return key == K_NUMBER || key == K_STRING;
}
static bool remainder_zero(LmdCompiler* c, AstBinaryNode* test, LmdValue* result) {
    bool unequal = test->op == OPERATOR_NE || test->op == OPERATOR_JS_STRICT_NE;
    if (!unequal && test->op != OPERATOR_EQ && test->op != OPERATOR_JS_STRICT_EQ) return false;
    if (test->right->node_type != AST_NODE_LITERAL ||
            ((AstLiteralNode*)test->right)->literal_type != AST_LITERAL_NUMBER ||
            ((AstLiteralNode*)test->right)->value.number_value != 0 ||
            test->left->node_type != AST_NODE_BINARY) return false;
    AstBinaryNode* remainder = (AstBinaryNode*)test->left;
    if (remainder->op != OPERATOR_MOD || remainder->right->node_type != AST_NODE_LITERAL ||
            ((AstLiteralNode*)remainder->right)->literal_type != AST_LITERAL_NUMBER) return false;
    double divisor = ((AstLiteralNode*)remainder->right)->value.number_value;
    if (divisor < 1 || divisor > 9007199254740992.0 || divisor != trunc(divisor)) return false;
    uint64_t integer_divisor = (uint64_t)divisor;
    if (integer_divisor & (integer_divisor - 1)) return false;
    LmdValue value = expression(c, remainder->left, false, true);
    MIR_reg_t zero;
    if (value.integer && !value.number_present) {
        zero = op(c, MIR_EQ, reg(c, op(c, MIR_AND, reg(c, value.reg), integer(c, integer_divisor - 1))), integer(c, 0));
    } else {
        unsigned power = 0;
        for (uint64_t d = integer_divisor; d > 1; d >>= 1) power++;
        MIR_reg_t bits = em_emit_double_bits(&c->em, to_number(c, value));
        MIR_reg_t magnitude = op(c, MIR_AND, reg(c, bits), integer(c, INT64_MAX));
        MIR_reg_t exponent = op(c, MIR_URSH, reg(c, magnitude), integer(c, 52));
        MIR_label_t exceptional = label(c), done = label(c);
        zero = constant(c, 0);
        MIR_reg_t shift = op(c, MIR_SUB, reg(c, exponent), integer(c, 1023 + power));
        // ordinary exponents need one guard; keep zero, tiny and huge Numbers off this path.
        branch(c, MIR_UBGE, exceptional, reg(c, shift), integer(c, 52));
        MIR_reg_t fraction = op(c, MIR_AND,
            reg(c, op(c, MIR_LSH, reg(c, magnitude), reg(c, shift))), integer(c, (UINT64_C(1) << 52) - 1));
        move(c, zero, reg(c, op(c, MIR_EQ, reg(c, fraction), integer(c, 0))));
        jump(c, done); put_label(c, exceptional);
        MIR_reg_t large = op(c, MIR_ULT,
            reg(c, op(c, MIR_SUB, reg(c, shift), integer(c, 52))), integer(c, 2047 - 1023 - power - 52));
        move(c, zero, reg(c, op(c, MIR_OR, reg(c, large),
            reg(c, op(c, MIR_EQ, reg(c, magnitude), integer(c, 0)))))); put_label(c, done);
    }
    *result = {unequal ? op(c, MIR_XOR, reg(c, zero), integer(c, 1)) : zero, K_BOOL};
    return true;
}
static bool string_concat(LmdCompiler* c, AstBinaryNode* node, LmdValue* result) {
    AstNode* leaves[LAMBDA_STRING_CONCAT_MAX_PARTS];
    int count = 0;
    AstNode* left = (AstNode*)node;
    const unsigned primitives = K_STRING | K_NUMBER | K_BOOL | K_NULL | K_UNDEFINED;
    while (left->node_type == AST_NODE_BINARY && count < LAMBDA_STRING_CONCAT_MAX_PARTS - 1) {
        AstBinaryNode* part = (AstBinaryNode*)left;
        unsigned right_kind = kind(c->program, part->right, c->inlining);
        if (part->op != OPERATOR_ADD || kind(c->program, part->left, c->inlining) != K_STRING ||
                !right_kind || (right_kind & ~primitives)) break;
        leaves[count++] = part->right; left = part->left;
    }
    if (count < 2) return false;
    leaves[count++] = left;
    MIR_type_t types[LAMBDA_STRING_CONCAT_MAX_PARTS]; MIR_op_t args[LAMBDA_STRING_CONCAT_MAX_PARTS];
    for (int i = 0; i < count; i++) {
        // only primitive conversions can be combined; retain source evaluation and conversion order.
        LmdValue part = to_string(c, expression(c, leaves[count - i - 1]));
        types[i] = MIR_T_P; args[i] = reg(c, payload(c, part.reg));
    }
    const char* helpers[] = {"fn_strcat3", "fn_strcat4", "fn_strcat5", "fn_strcat6"};
    MIR_reg_t joined;
    if (count <= 6) joined = em_call_with_args(&c->em, helpers[count - 3], MIR_T_P, count, types, args, true);
    else {
        // reuse Lambda's variadic ABI and precise root handling for long primitive chains.
        MIR_var_t prefix[] = {{MIR_T_I64, "owned", 0}, {MIR_T_I64, "count", 0}};
        MIR_op_t values[] = {integer(c, 0), integer(c, count)};
        joined = em_emit_vararg_call(&c->em, "fn_strcat_many", MIR_T_P, 1, 2, prefix, values, count, args);
    }
    MIR_label_t valid = label(c), invalid = label(c);
    branch_truth(c, invalid, joined, false);
    branch(c, MIR_BNE, valid, reg(c, joined), relocated(c, (uint64_t)&STR_ERROR));
    put_label(c, invalid); fail(c, LMD_MVP_MEMORY, (AstNode*)node); put_label(c, valid);
    joined = em_call_1(&c->em, "fn_string_freeze", MIR_T_P, MIR_T_P, reg(c, joined), true);
    *result = boxed(c, op(c, MIR_OR, reg(c, joined), integer(c, (uint64_t)LMD_TYPE_STRING << 56)), K_STRING);
    return true;
}
static LmdValue expression(LmdCompiler* c, AstNode* n, bool borrow_scalar, bool numeric, bool chain_continuation) {
    bool optional_delete = n && n->node_type == AST_NODE_UNARY && ((AstUnaryNode*)n)->op == OPERATOR_JS_DELETE &&
        js_ast_has_optional_chain(((AstUnaryNode*)n)->operand);
    if (n && !chain_continuation && (js_ast_has_optional_chain(n) || optional_delete)) {
        MIR_reg_t output = constant(c, optional_delete ? ITEM_TRUE : ITEM_JS_UNDEFINED);
        MIR_label_t previous = c->optional_exit, done = label(c); c->optional_exit = done;
        LmdValue value = box(c, expression(c, n, false, false, true));
        move(c, output, reg(c, value.reg)); put_label(c, done); c->optional_exit = previous;
        return boxed(c, output, optional_delete ? K_BOOL : semantic(value) | K_UNDEFINED);
    }
    if (!n) return boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
    switch (n->node_type) {
    case AST_NODE_AWAIT: {
        LmdValue value = box(c, expression(c, ((JsAwaitNode*)n)->argument));
        MIR_reg_t resumed = emit_await(c, value.reg);
        check_error(c, resumed);
        return stable_item(c, resumed);
    }
    case AST_NODE_YIELD: {
        JsYieldNode* yield = (JsYieldNode*)n;
        LmdValue value = box(c, expression(c, yield->argument));
        if (c->compact_generator_kind) {
            MIR_reg_t parked = em_call_2(&c->em, "mvp_lmd_compact_generator_park", MIR_T_I64,
                MIR_T_I64, reg(c, value.reg), MIR_T_I64, integer(c, yield->delegate ? 2 : 1), true);
            check_error(c, parked);
            return boxed(c, constant(c, ITEM_JS_UNDEFINED));
        }
        bool async = c->function->ast->is_async;
        MIR_reg_t resumed = em_call_2(&c->em, async ? "js_gen_park" : "mvp_lmd_generator_park", MIR_T_I64,
            MIR_T_I64, reg(c, value.reg), MIR_T_I64,
            integer(c, async ? (yield->delegate ? JS_GEN_PARK_DELEGATE : JS_GEN_PARK_YIELD) : yield->delegate ? 2 : 0), true);
        if (async) {
            check_error(c, resumed); LmdValue result = stable_item(c, resumed);
            MIR_label_t normal = label(c), throwing = label(c);
            MIR_reg_t signal = em_call_1(&c->em, "js_gen_is_return_signal", MIR_T_I64, MIR_T_I64, reg(c, result.reg), true);
            branch_truth(c, throwing, signal, false);
            MIR_reg_t returned = em_call_1(&c->em, "js_gen_return_signal_value", MIR_T_I64, MIR_T_I64, reg(c, result.reg), true);
            return_value(c, stable_item(c, returned)); put_label(c, throwing);
            signal = em_call_1(&c->em, "js_gen_is_throw_signal", MIR_T_I64, MIR_T_I64, reg(c, result.reg), true);
            branch_truth(c, normal, signal, false);
            MIR_reg_t thrown = em_call_1(&c->em, "js_gen_throw_signal_value", MIR_T_I64, MIR_T_I64, reg(c, result.reg), true);
            MIR_reg_t error = em_call_2(&c->em, "mvp_lmd_throw", MIR_T_I64, MIR_T_I64, reg(c, thrown), MIR_T_I64, integer(c, 0), true);
            return_error(c, error); put_label(c, normal); return result;
        }
        check_error(c, resumed); LmdValue result = stable_item(c, resumed);
        MIR_reg_t operation = em_call_0(&c->em, "mvp_lmd_generator_resume_kind", MIR_T_I64, true);
        MIR_label_t throwing = label(c), normal = label(c);
        branch(c, MIR_BNE, throwing, reg(c, operation), integer(c, 1));
        return_value(c, result); put_label(c, throwing);
        branch(c, MIR_BNE, normal, reg(c, operation), integer(c, 2));
        MIR_reg_t error = em_call_2(&c->em, "mvp_lmd_throw", MIR_T_I64,
            MIR_T_I64, reg(c, result.reg), MIR_T_I64, integer(c, 0), true);
        return_error(c, error); put_label(c, normal); return result;
    }
    case JS_AST_NODE_REGEX: {
        JsRegexNode* literal = (JsRegexNode*)n;
        String* pattern = name_pool_create_len(c->program->frontend->name_pool, literal->pattern, literal->pattern_len);
        String* flags = name_pool_create_len(c->program->frontend->name_pool, literal->flags, literal->flags_len);
        MIR_reg_t result = em_call_3(&c->em, "mvp_lmd_regexp_new", MIR_T_I64,
            MIR_T_P, relocated(c, (uint64_t)c->program->library), MIR_T_I64, relocated(c, s2it(pattern)),
            MIR_T_I64, relocated(c, s2it(flags)), true);
        check_error(c, result); return boxed(c, result, K_OBJECT);
    }
    case AST_NODE_LITERAL: {
        AstLiteralNode* l = (AstLiteralNode*)n;
        if (l->is_bigint) {
            MIR_reg_t result = em_call_2(&c->em, "bigint_from_string", MIR_T_I64,
                MIR_T_P, relocated(c, (uint64_t)l->bigint_str->chars), MIR_T_I64, integer(c, l->bigint_str->len), true);
            check_error(c, result); return boxed(c, result, K_BIGINT);
        }
        if (l->literal_type == AST_LITERAL_NUMBER) return number(c, l->value.number_value);
        if (l->literal_type == AST_LITERAL_STRING)
            return boxed(c, relocated_constant(c, s2it(l->value.string_value)), K_STRING);
        if (l->literal_type == AST_LITERAL_BOOLEAN) return {constant(c, l->value.boolean_value), K_BOOL};
        return boxed(c, constant(c, l->literal_type == AST_LITERAL_NULL ? ITEM_NULL : ITEM_JS_UNDEFINED),
            l->literal_type == AST_LITERAL_NULL ? K_NULL : K_UNDEFINED);
    }
    case JS_AST_NODE_TEMPLATE_LITERAL: {
        JsTemplateLiteralNode* literal = (JsTemplateLiteralNode*)n;
        AstNode* next = literal->expressions;
        LmdValue result = text(c, "");
        for (AstNode* quasi = literal->quasis; quasi; quasi = quasi->next) {
            String* cooked = ((JsTemplateElementNode*)quasi)->cooked;
            LmdValue part = boxed(c, relocated_constant(c, s2it(cooked)), K_STRING);
            if (quasi == literal->quasis) result = part;
            else result = binary_value(c, OPERATOR_ADD, result, part);
            if (next) {
                part = to_string(c, expression(c, next));
                result = binary_value(c, OPERATOR_ADD, result, part); next = next->next;
            }
        }
        return result;
    }
    case JS_AST_NODE_TAGGED_TEMPLATE: {
        JsTaggedTemplateNode* tagged = (JsTaggedTemplateNode*)n;
        bool member = tagged->tag->node_type == AST_NODE_MEMBER_EXPR || tagged->tag->node_type == AST_NODE_INDEX_EXPR;
        LmdReference ref = {};
        LmdBinding* binding = tagged->tag->node_type == AST_NODE_IDENT ? identifier_binding(c->program, (AstIdentNode*)tagged->tag) : NULL;
        bool eval = tagged->tag->node_type == AST_NODE_IDENT && eval_reference_site(c->program, tagged->tag);
        bool dynamic = eval || (binding && binding->with_lookup);
        if (eval) ref = eval_reference(c, (AstIdentNode*)tagged->tag);
        else if (dynamic) ref = with_reference(c, binding, tagged->tag);
        if (eval) ref.with_object = eval_reference_operation(c, ref.eval_reference, JS_INTERP_REFERENCE_RECEIVER).reg;
        LmdValue callee = dynamic ? box(c, read_reference(c, ref, tagged->tag)) :
            member ? capture_member_callee(c, tagged->tag, n, &ref, false) : box(c, expression(c, tagged->tag));
        uint32_t slot = c->program->template_slots[ast_index_find(&c->program->frontend->ast_index, n)] - 1;
        MIR_reg_t object = em_call_3(&c->em, "mvp_lmd_template_object", MIR_T_I64,
            MIR_T_P, reg(c, c->unit), MIR_T_P, relocated(c, (uint64_t)tagged->quasi), MIR_T_I64, integer(c, slot), true);
        check_error(c, object);
        int count = ast_linked_node_count(tagged->quasi->expressions) + 1;
        LmdValue* values = (LmdValue*)mem_calloc(count, sizeof(LmdValue), MEM_CAT_TEMP);
        if (!values) { mvp_lmd_program_diagnostic(c->program, n, "template argument allocation"); return boxed(c, object); }
        values[0] = boxed(c, object, K_ARRAY);
        int i = 1;
        for (AstNode* node = tagged->quasi->expressions; node; node = node->next)
            values[i++] = box(c, expression(c, node));
        // reuse normal call capture so tag access precedes substitutions and member receivers survive.
        AstNode first = {}; first.next = tagged->quasi->expressions;
        AstCallNode invocation = {}; invocation.node_type = AST_NODE_CALL_EXPR;
        invocation.source_span = n->source_span; invocation.callee = tagged->tag; invocation.arguments = &first;
        LmdCallCapture captured = {callee, values};
        if (dynamic || member) captured.receiver = boxed(c, dynamic ? ref.with_object : ref.receiver ? ref.receiver : ref.owner.reg);
        return call(c, &invocation, &captured);
    }
    case AST_NODE_IDENT: {
        AstIdentNode* id = (AstIdentNode*)n;
        if (!id->entry && named(id->name, "import.meta")) {
            MIR_reg_t value = em_call_1(&c->em, "js_module_import_meta", MIR_T_I64,
                MIR_T_P, relocated(c, (uint64_t)c->program->source_module), true);
            check_error(c, value); return boxed(c, value, K_OBJECT);
        }
        // inlined bodies retain their own receiver even inside script/static initialization.
        if (!c->inlining && !c->initializer_class && c->program->source_module && named(id->name, "this")) {
            LmdFunction* function = c->function;
            while (function->ast && function->ast->node_type == AST_NODE_ARROW_FUNC) function = function->parent;
            if (!function->ast) return boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
        }
        if (!c->inlining && !c->initializer_class && named(id->name, "this")) {
            LmdFunction* owner = c->function;
            while (owner->ast && owner->ast->node_type == AST_NODE_ARROW_FUNC) owner = owner->parent;
            if (!owner->ast) {
                // Script arrows read their realm's lexical global this, independent of call receivers.
                MIR_reg_t slots = em_load_at(&c->em, c->unit, offsetof(MvpLmdProgram, slots), MIR_T_I64, "program_slots");
                return boxed(c, em_load_at(&c->em, slots, c->program->global_slot * sizeof(Item), MIR_T_I64, "global_receiver"), K_OBJECT);
            }
        }
        if (!c->inlining && c->initializer_class && named(id->name, "this")) return boxed(c, c->receiver, K_FUNCTION);
        if (c->inlining && c->inlining->receiver_cell &&
                (named(id->name, "this") || named(id->name, "new.target"))) {
            MIR_reg_t value = em_load_at(&c->em, em_array_element_address(&c->em, c->inlining->receiver_cell,
                constant(c, named(id->name, "this") ? 0 : 1), 8), 0, MIR_T_I64, "inline_receiver");
            if (named(id->name, "this")) check_tdz(c, NULL, value, n);
            return boxed(c, value);
        }
        if (c->inlining && c->inlining->receiver &&
                (named(id->name, "this") || named(id->name, "new.target")))
            return named(id->name, "this")
                ? boxed(c, op(c, MIR_OR, reg(c, c->inlining->receiver), integer(c, 0)))
                : boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
        if ((c->function->home || c->function->lexical_receiver || c->function->observes_receiver) &&
                (named(id->name, "this") || named(id->name, "new.target"))) {
            bool constructor = c->function->home && c->function->id == c->function->home->constructor_id;
            MIR_reg_t value = named(id->name, "this") ? c->receiver : c->new_target;
            if (c->function->lexical_receiver || (constructor && c->receiver_cell)) value = em_load_at(&c->em,
                em_array_element_address(&c->em, c->receiver_cell,
                    constant(c, named(id->name, "this") ? 0 : 1), 8), 0, MIR_T_I64, "lexical_receiver");
            // ordinary calls already bind this; only constructor/lexical receivers can retain TDZ.
            if (named(id->name, "this") && (constructor || c->function->lexical_receiver))
                check_tdz(c, NULL, value, n);
            // preserve the value of an earlier this read across a later super() call.
            unsigned hint = K_ANY;
            if (named(id->name, "this") && c->function->object_home) {
                AstNode* parent = ast_index_parent(&c->program->frontend->ast_index, (AstNode*)c->function->ast);
                // private static initializers receive their class constructor through the sole call edge.
                if (parent && (parent->node_type == JS_AST_NODE_STATIC_BLOCK ||
                        (parent->node_type == AST_NODE_FIELD && ((AstClassFieldNode*)parent)->is_static)))
                    hint = K_FUNCTION;
            }
            return boxed(c, op(c, MIR_OR, reg(c, value), integer(c, 0)), hint);
        }
        if ((c->function->home || c->function->object_home || c->function->lexical_super) && named(id->name, "super")) {
            MIR_reg_t receiver = c->receiver_cell ? em_load_at(&c->em,
                em_array_element_address(&c->em, c->receiver_cell, constant(c, 0), 8), 0, MIR_T_I64, "super_receiver") : c->receiver;
            if (c->function->lexical_receiver ||
                    (c->function->home && c->function->id == c->function->home->constructor_id))
                check_tdz(c, NULL, receiver, n);
            MIR_reg_t base = em_call_2(&c->em, "mvp_lmd_class_super", MIR_T_I64,
                MIR_T_I64, reg(c, c->self), MIR_T_I64, integer(c, 0), true);
            check_error(c, base); return boxed(c, base, K_OBJECT);
        }
        LmdBinding* b = identifier_binding(c->program, id);
        return read_binding(c, b, n, borrow_scalar);
    }
    case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR: case AST_NODE_ARROW_FUNC:
        return new_function(c, function(c->program, n));
    case AST_NODE_CLASS_EXPR: return class_expression(c, (AstClassNode*)n);
    case AST_NODE_CALL_EXPR: return call(c, (AstCallNode*)n);
    case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR: {
        AstFieldNode* field = (AstFieldNode*)n;
        LmdBinding* intrinsic = !field->computed && field->object->node_type == AST_NODE_IDENT
            ? identifier_binding(c->program, (AstIdentNode*)field->object) : NULL;
        if (intrinsic && intrinsic->intrinsic == I_MATH && !c->program->math_observed && named(member_spelling(field), "PI"))
            return number(c, M_PI);
        if (intrinsic && intrinsic->intrinsic == I_NUMBER) {
            String* name = member_spelling(field);
            if (named(name, "POSITIVE_INFINITY")) return number(c, INFINITY);
            if (named(name, "NEGATIVE_INFINITY")) return number(c, -INFINITY);
            if (named(name, "NaN")) return number(c, NAN);
        }
        LmdRegionRead* read = numeric_region_read(c->program, c->inlining ? c->inlining->region : NULL, n);
        if (read && c->inlining && c->inlining->region == read->region)
            return c->inlining->region_values[read->index];
        return read_reference(c, reference(c, n, false, false, true), n, false, borrow_scalar, numeric);
    }
    case AST_NODE_ASSIGN: {
        AstAssignNode* a = (AstAssignNode*)n;
        if (a->left->node_type == AST_NODE_MAP_PATTERN) {
            LmdValue value = box(c, expression(c, a->right));
            bind_pattern(c, a->left, value, false); return value;
        }
        if (a->left->node_type == AST_NODE_ARRAY || a->left->node_type == AST_NODE_ARRAY_PATTERN) {
            AstNode* parent = ast_index_parent(&c->program->frontend->ast_index, n);
            bool literal = !c->function->eval_lookup && a->right->node_type == AST_NODE_ARRAY && js_ast_simple_array_pattern(a->left) &&
                pattern_iterators_are_intrinsic(c->program);
            if (literal) for (AstNode* e = ((AstArrayNode*)a->right)->item; e; e = e->next)
                if (e->node_type == AST_NODE_SPREAD || e->node_type == AST_NODE_NULL) literal = false;
            if (literal && parent && parent->node_type == AST_NODE_EXPR_STMT &&
                    (c->function->id || c->inlining)) {
                int count = ast_linked_node_count(((AstArrayNode*)a->right)->item), i = 0;
                LmdValue* values = (LmdValue*)mem_calloc(count, sizeof(LmdValue), MEM_CAT_TEMP);
                // snapshot every RHS before ordered writes; extra elements still run for their effects.
                for (AstNode* e = ((AstArrayNode*)a->right)->item; e; e = e->next)
                    values[i++] = expression(c, e);
                i = 0;
                for (AstNode* e = ((AstArrayNode*)a->left)->item; e; e = e->next, i++)
                    write_binding(c, identifier_binding(c->program, (AstIdentNode*)e),
                        i < count ? values[i] : boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED), e);
                mem_free(values);
                return boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
            }
            LmdValue owner = box(c, expression(c, a->right));
            if (literal) {
                int i = 0;
                for (AstNode* e = ((AstArrayNode*)a->left)->item; e; e = e->next, i++)
                    write_binding(c, identifier_binding(c->program, (AstIdentNode*)e),
                        array_read(c, {NULL, owner, constant(c, i), true, i}), e);
            } else bind_pattern(c, a->left, owner, false);
            return owner;
        }
        if (a->op == OPERATOR_JS_AND_ASSIGN || a->op == OPERATOR_JS_OR_ASSIGN || a->op == OPERATOR_JS_NULLISH_ASSIGN)
            return logical(c, a->op, a->left, a->right, true);
        LmdReference ref = reference(c, a->left, false, a->op == OPERATOR_ASSIGN);
        LmdValue old = {};
        bool consume = a->op != OPERATOR_ASSIGN && numeric_operands(compound_operator(a->op),
            kind(c->program, a->left, c->inlining), kind(c->program, a->right, c->inlining),
            !c->program->coercion_callbacks && !c->program->bigints && !c->program->symbols &&
                immediate_scalar_operand(c, a->right, true));
        if (a->op != OPERATOR_ASSIGN) old = read_reference(c, ref, a->left, false, false, consume);
        LmdValue rhs = expression(c, a->right, false, consume);
        if (a->op != OPERATOR_ASSIGN) rhs = binary_value(c, compound_operator(a->op), old, rhs);
        write_reference(c, ref, rhs, n); return rhs;
    }
    case AST_NODE_UNARY: {
        AstUnaryNode* u = (AstUnaryNode*)n;
        if (u->op == OPERATOR_JS_DELETE) {
            if (u->operand->node_type == AST_NODE_IDENT) {
                AstIdentNode* id = (AstIdentNode*)u->operand;
                LmdBinding* b = identifier_binding(c->program, id);
                if (eval_reference_site(c->program, u->operand)) return eval_reference_operation(c,
                    eval_reference(c, id).eval_reference, JS_INTERP_REFERENCE_DELETE);
                if (b && b->with_lookup)
                    return with_reference_operation(c, with_reference(c, b, u->operand), u->operand, LMD_PROP_DELETE);
                if (b && !b->reflected_global) return {constant(c, 0), K_BOOL};
                if (c->program->test262_host && c->program->dynamic_source)
                    return boxed(c, global_binding_access(c, u->operand, false, 0, false, id->name, true), K_BOOL);
                MIR_reg_t owner = em_load_at(&c->em, module_slots(c), c->program->global_slot * sizeof(Item), MIR_T_I64, "delete_global");
                return boxed(c, property_access(c, LMD_PROP_DELETE, owner, relocated_constant(c, s2it(id->name))), K_BOOL);
            }
            if (u->operand->node_type != AST_NODE_MEMBER_EXPR && u->operand->node_type != AST_NODE_INDEX_EXPR) {
                expression(c, u->operand); return {constant(c, 1), K_BOOL};
            }
            AstFieldNode* field = (AstFieldNode*)u->operand;
            bool super = field->object->node_type == AST_NODE_IDENT && named(((AstIdentNode*)field->object)->name, "super");
            LmdReference ref = reference(c, u->operand, true, super);
            if (super) {
                // a super reference rejects Delete before ToPropertyKey or null-base validation.
                fail(c, LMD_MVP_REFERENCE, n); return {constant(c, 1), K_BOOL};
            }
            if (semantic(ref.owner) & (K_NULL | K_UNDEFINED)) {
                MIR_label_t valid = label(c);
                branch_truth(c, valid, nullish(c, ref.owner), false);
                fail(c, LMD_MVP_TYPE, n); put_label(c, valid);
            }
            LmdValue owner = ref.owner;
            if (semantic(owner) & (K_STRING | K_NUMBER | K_BOOL | K_BIGINT | K_SYMBOL)) {
                MIR_reg_t lookup = em_new_reg(&c->em, "delete_lookup_base", MIR_T_I64);
                move(c, lookup, reg(c, owner.reg));
                MIR_label_t primitive = label(c), ready = label(c);
                em_guard_container(&c->em, owner.reg, LMD_TYPE_RAW_POINTER, primitive);
                jump(c, ready); put_label(c, primitive);
                MIR_reg_t object = em_call_2(&c->em, "mvp_lmd_box_primitive", MIR_T_I64,
                    MIR_T_I64, reg(c, owner.reg), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), true);
                check_error(c, object); move(c, lookup, reg(c, object)); put_label(c, ready);
                // boxing changes primitive alternatives only; arrays/functions retain their carriers.
                owner = boxed(c, lookup, K_OBJECT | (semantic(owner) &
                    (K_ARRAY | K_FUNCTION | K_MAP | K_TYPED_ARRAY)));
            }
            MIR_reg_t deleted = property_access(c, LMD_PROP_DELETE, owner.reg, ref.name,
                0, NULL, false, NULL, semantic(owner) == K_OBJECT);
            check_error(c, deleted); return boxed(c, deleted, K_BOOL);
        }
        if (u->op == OPERATOR_JS_INCREMENT || u->op == OPERATOR_JS_DECREMENT) {
            LmdReference ref = reference(c, u->operand);
            bool bigint = c->program->bigints && (kind(c->program, u->operand, c->inlining) & K_BIGINT);
            LmdValue before = read_reference(c, ref, n, false, false, !bigint);
            if (bigint) {
                MIR_reg_t previous = em_new_reg(&c->em, "update_previous", MIR_T_I64);
                MIR_reg_t updated = em_new_reg(&c->em, "update_value", MIR_T_I64);
                MIR_label_t numeric = label(c), done = label(c);
                branch(c, MIR_BNE, numeric, reg(c, tag(c, before)), integer(c, LMD_TYPE_DECIMAL));
                move(c, previous, reg(c, box(c, before).reg));
                MIR_reg_t result = em_call_3(&c->em, "mvp_lmd_bigint_binary", MIR_T_I64,
                    MIR_T_I64, reg(c, previous), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED),
                    MIR_T_I64, integer(c, u->op), true);
                check_error(c, result); move(c, updated, reg(c, result)); jump(c, done);
                put_label(c, numeric);
                LmdValue number_before = {to_number(c, before), K_NUMBER};
                move(c, previous, reg(c, box(c, number_before).reg));
                move(c, updated, reg(c, box(c, binary_value(c,
                    u->op == OPERATOR_JS_INCREMENT ? OPERATOR_ADD : OPERATOR_SUB, number_before, number(c, 1))).reg));
                put_label(c, done);
                LmdValue after = boxed(c, updated, kind(c->program, n, c->inlining));
                write_reference(c, ref, after, n);
                return u->prefix ? after : boxed(c, previous, semantic(after));
            }
            if (semantic(before) != K_NUMBER) before = {to_number(c, before), K_NUMBER};
            LmdValue after = binary_value(c, u->op == OPERATOR_JS_INCREMENT ? OPERATOR_ADD : OPERATOR_SUB,
                before, number(c, 1));
            write_reference(c, ref, after, n); return u->prefix ? after : before;
        }
        LmdValue v = {};
        if (u->op == OPERATOR_JS_TYPEOF && u->operand->node_type == AST_NODE_IDENT) {
            AstIdentNode* id = (AstIdentNode*)u->operand;
            // receiver/meta reads still evaluate their value and preserve initialization errors.
            bool receiver_value = named(id->name, "this") || named(id->name, "new.target") ||
                named(id->name, "import.meta");
            LmdBinding* binding = identifier_binding(c->program, id);
            if (eval_reference_site(c->program, u->operand))
                v = eval_reference_operation(c, eval_reference(c, id).eval_reference, JS_INTERP_REFERENCE_TYPEOF);
            else if (binding && binding->with_lookup)
                v = with_reference_operation(c, with_reference(c, binding, u->operand), u->operand, LMD_PROP_GET, {}, true);
            // reflected intrinsic names can be deleted or absent in a host profile;
            // typeof must allow that miss while lexical bindings retain their TDZ check.
            if (!v.reg && !receiver_value && (!binding || binding->reflected_intrinsic)) {
                if (!c->program->global_receiver) return text(c, "undefined");
                v = boxed(c, global_binding_access(c, u->operand, false, 0, true));
            }
        }
        if (!v.reg) v = expression(c, u->operand, false,
            !(kind(c->program, u->operand, c->inlining) &
                (K_BIGINT | K_OBJECT | K_ARRAY | K_MAP | K_TYPED_ARRAY | K_FUNCTION)) &&
            (u->op == OPERATOR_POS || u->op == OPERATOR_NEG || u->op == OPERATOR_JS_BIT_NOT));
        if (u->op == OPERATOR_NOT) return {op(c, MIR_XOR, reg(c, truth(c, v)), integer(c, 1)), K_BOOL};
        if (u->op == OPERATOR_JS_VOID) return boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
        if (u->op == OPERATOR_JS_TYPEOF) {
            MIR_reg_t tid = tag(c, v), result = em_new_reg(&c->em, "typeof", MIR_T_I64);
            MIR_label_t done = label(c);
            TypeId types[] = {LMD_TYPE_UNDEFINED, LMD_TYPE_BOOL, LMD_TYPE_FLOAT, LMD_TYPE_STRING, LMD_TYPE_FUNC, LMD_TYPE_DECIMAL, LMD_TYPE_SYMBOL};
            const char* names[] = {"undefined", "boolean", "number", "string", "function", "bigint", "symbol"};
            move(c, result, reg(c, text(c, "object").reg));
            if (c->program->property_callbacks) {
                MIR_label_t ordinary = label(c);
                branch(c, MIR_BNE, ordinary, reg(c, tid), integer(c, LMD_TYPE_MAP));
                MIR_reg_t callable = em_call_1(&c->em, "mvp_lmd_is_callable", MIR_T_I64,
                    MIR_T_I64, reg(c, box(c, v).reg), true);
                branch(c, MIR_BEQ, done, reg(c, callable), integer(c, 0));
                move(c, result, reg(c, text(c, "function").reg)); jump(c, done); put_label(c, ordinary);
            }
            for (int i = 0; i < (c->program->symbols ? 7 : c->program->bigints ? 6 : 5); i++) {
                MIR_label_t next = label(c);
                branch(c, MIR_BNE, next, reg(c, tid), integer(c, types[i]));
                move(c, result, reg(c, text(c, names[i]).reg)); jump(c, done); put_label(c, next);
            }
            put_label(c, done); return boxed(c, result, K_STRING);
        }
        v = primitive_operand(c, v, 1);
        if (c->program->bigints && (semantic(v) & K_BIGINT)) {
            MIR_reg_t result = em_new_reg(&c->em, "unary_numeric", MIR_T_I64);
            MIR_label_t numeric = label(c), done = label(c);
            branch(c, MIR_BNE, numeric, reg(c, tag(c, v)), integer(c, LMD_TYPE_DECIMAL));
            MIR_reg_t big = em_call_3(&c->em, "mvp_lmd_bigint_binary", MIR_T_I64,
                MIR_T_I64, reg(c, box(c, v).reg), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED),
                MIR_T_I64, integer(c, u->op), true);
            check_error(c, big); move(c, result, reg(c, big)); jump(c, done);
            put_label(c, numeric);
            LmdValue value = {to_number(c, v), K_NUMBER};
            if (u->op == OPERATOR_NEG) {
                MIR_reg_t negative = em_new_reg(&c->em, "unary_negative", MIR_T_D);
                em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_DNEG, reg(c, negative), reg(c, value.reg)));
                value.reg = negative;
            } else if (u->op == OPERATOR_JS_BIT_NOT)
                value = {op(c, MIR_XOR, reg(c, int32(c, value)), integer(c, UINT64_MAX)), K_NUMBER, false, 0, true};
            move(c, result, reg(c, box(c, value).reg)); put_label(c, done);
            return boxed(c, result, kind(c->program, n, c->inlining));
        }
        if (u->op == OPERATOR_JS_BIT_NOT) {
            MIR_reg_t bits = op(c, MIR_XOR, reg(c, int32(c, v)), integer(c, UINT64_MAX));
            return {bits, K_NUMBER, false, 0, true};
        }
        if (u->op == OPERATOR_POS && semantic(v) == K_NUMBER) return v;
        if (u->op == OPERATOR_NEG && v.literal) return number(c, -v.number);
        if (u->op == OPERATOR_NEG && v.integer && !v.number_present && v.range.state == 1 &&
                (v.range.lower > 0 || v.range.upper < 0)) {
            MIR_reg_t negated = em_new_reg(&c->em, "negative_integer", MIR_T_I64);
            em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_NEG, reg(c, negated), reg(c, v.reg)));
            return {negated, K_NUMBER, false, 0, true, finite_range(-v.range.upper, -v.range.lower)};
        }
        MIR_reg_t d = to_number(c, v);
        if (u->op == OPERATOR_POS) return {d, K_NUMBER};
        MIR_reg_t result = em_new_reg(&c->em, "negate", MIR_T_D);
        em_emit_insn(&c->em, MIR_new_insn(c->em.ctx, MIR_DNEG, reg(c, result), reg(c, d))); return {result, K_NUMBER};
    }
    case AST_NODE_BINARY: {
        AstBinaryNode* b = (AstBinaryNode*)n;
        if (b->op == OPERATOR_IN && b->left->node_type == AST_NODE_IDENT) {
            LmdBinding* name = identifier_binding(c->program, (AstIdentNode*)b->left);
            if (name && name->private_name) {
                MIR_reg_t key = binding_item(c, name);
                LmdValue owner = box(c, expression(c, b->right));
                MIR_reg_t result = em_call_4(&c->em, "mvp_lmd_private_element", MIR_T_I64,
                    MIR_T_I64, reg(c, owner.reg), MIR_T_I64, reg(c, key), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED),
                    MIR_T_I64, integer(c, LMD_PRIVATE_HAS), true);
                check_error(c, result); return boxed(c, result, K_BOOL);
            }
        }
        LmdValue divisible;
        if (remainder_zero(c, b, &divisible)) return divisible;
        LmdValue concatenated;
        if (b->op == OPERATOR_ADD && string_concat(c, b, &concatenated)) return concatenated;
        if (b->op == OPERATOR_AND || b->op == OPERATOR_OR || b->op == OPERATOR_JS_NULLISH_COALESCE)
            return logical(c, b->op, b->left, b->right);
        bool consume = numeric_operands(b->op, kind(c->program, b->left, c->inlining),
            kind(c->program, b->right, c->inlining),
            !c->program->coercion_callbacks && !c->program->bigints && !c->program->symbols &&
                immediate_scalar_operand(c, b->right, true));
        MirNumericOpPlan plan = {};
        bool integer_consumer = (em_numeric_op_plan(b->op, &plan) && plan.is_comparison) ||
            (b->op >= OPERATOR_JS_BIT_AND && b->op <= OPERATOR_JS_URSHIFT);
        if (consume && integer_consumer && range(c->program, b->left, true, true).state == 1 &&
                range(c->program, b->right, true, true).state == 1) consume = false;
        // numeric consumers finish before a safepoint; a left borrow also needs an inert RHS.
        bool right_borrow = consume && immediate_scalar_operand(c, b->right);
        LmdValue left = expression(c, b->left, right_borrow && immediate_scalar_operand(c, b->left), consume);
        LmdValue right = expression(c, b->right, right_borrow, consume);
        if (b->op == OPERATOR_JS_INSTANCEOF) {
            MIR_reg_t result = em_call_3(&c->em, c->program->property_callbacks ? "mvp_lmd_instanceof_dynamic" : "mvp_lmd_instanceof", MIR_T_I64,
                MIR_T_I64, reg(c, box(c, left).reg), MIR_T_I64, reg(c, box(c, right).reg),
                MIR_T_I64, integer(c, c->program->property_callbacks ? 0 : 2), true);
            check_error(c, result); return boxed(c, result, K_BOOL);
        }
        if (b->op == OPERATOR_IN) {
            LmdValue name = canonical_key(c, left);
            MIR_reg_t has = property_access(c, LMD_PROP_HAS, box(c, right).reg, name.reg);
            check_error(c, has); return boxed(c, has, K_BOOL);
        }
        return binary_value(c, b->op, left, right);
    }
    case AST_NODE_CONDITIONAL_EXPR: {
        AstIfNode* b = (AstIfNode*)n;
        bool numeric = kind(c->program, n, c->inlining) == K_NUMBER;
        MIR_reg_t result = em_new_reg(&c->em, "conditional", numeric ? MIR_T_D : MIR_T_I64);
        MIR_label_t alternate = label(c), done = label(c);
        branch_condition(c, b->test, alternate, false);
        LmdValue yes = expression(c, b->then);
        move(c, result, reg(c, numeric ? to_number(c, yes) : box(c, yes).reg), numeric); jump(c, done);
        put_label(c, alternate); LmdValue no = expression(c, b->otherwise);
        move(c, result, reg(c, numeric ? to_number(c, no) : box(c, no).reg), numeric);
        put_label(c, done); return numeric ? LmdValue{result, K_NUMBER} : boxed(c, result);
    }
    case AST_NODE_SEQ: {
        LmdValue v = {};
        for (AstNode* a = ((AstArrayNode*)n)->item; a; a = a->next) v = expression(c, a);
        return v;
    }
    case AST_NODE_NEW_EXPR: {
        AstCallNode* call = (AstCallNode*)n;
        LmdBinding* b = call->callee->node_type == AST_NODE_IDENT
            ? identifier_binding(c->program, (AstIdentNode*)call->callee) : NULL;
        if (b && b->intrinsic == I_ARRAY) return array_construct(c, call);
        if (b && b->intrinsic == I_OBJECT) return object_construct(c, call);
        LmdObjectPlan* plan = object_plan(c->program, n);
        LmdScalarFactoryPlan* factory = c->inlining ? scalar_factory_plan(c->inlining->scalar_return) : NULL;
        if (factory && factory->value == n) plan = &factory->object;
        if (plan && plan->constructor && plan->scalar_binding) {
            // preserve constructor TDZ and all argument effects before installing the virtual fields.
            expression(c, call->callee);
            LmdValue* values = call_arguments(c, call, false);
            LmdInlineFrame frame = {}; frame.parent = c->inlining; frame.function = plan->constructor;
            frame.scalar_receiver = plan;
            LmdInlineBody body = {NULL, ((AstBlockNode*)plan->constructor->ast->body)->statements, NULL, false};
            bool guarded = false; MIR_label_t done = label(c);
            inline_call_body(c, frame, body, call->arguments, values,
                ast_linked_node_count(call->arguments), done, &guarded);
            put_label(c, done); mem_free(values);
            return boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
        }
        bool native_typed = b && !c->program->typed_storage &&
            b->intrinsic >= I_INT32_ARRAY && b->intrinsic <= I_FLOAT64_ARRAY;
        bool native_map = b && b->intrinsic == I_MAP && !c->program->iterators;
        // the public dispatcher also owns nonconstructible globals and their
        // argument effects; only the admitted native storage recipes bypass it.
        if (c->program->receiver_abi && !native_typed && !native_map) {
            LmdValue constructor = box(c, expression(c, call->callee));
            LmdFunction* ordinary = b ? b->target : NULL;
            LmdObjectPlan* layout = ordinary ? object_plan(c->program, (AstNode*)ordinary->ast, true) : NULL;
            if (layout && !call->interp_has_spread_args && !compact_property_dispatch(c)) {
                LmdValue* values = call_arguments(c, call, true);
                int count = ast_linked_node_count(call->arguments);
                MIR_label_t slow = label(c), done = label(c);
                MIR_reg_t joined = em_new_reg(&c->em, "source_constructed", MIR_T_I64);
                em_guard_container(&c->em, constructor.reg, LMD_TYPE_FUNC, slow);
                branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, constructor.reg,
                    offsetof(Function, entry_abi), MIR_T_U8, "constructor_abi")), integer(c, FN_ENTRY_ABI_MVP_LMD));
                branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, constructor.reg,
                    offsetof(Function, ptr), MIR_T_I64, "constructor_entry")), MIR_new_ref_op(c->em.ctx, ordinary->forward));
                branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, constructor.reg,
                    offsetof(Function, runtime_context), MIR_T_I64, "constructor_context")), reg(c, c->em.frame.runtime));
                MvpLmdCallable marker = {};
                branch(c, MIR_BNE, slow, reg(c, em_load_at(&c->em, constructor.reg,
                    (char*)&marker.program - (char*)&marker, MIR_T_I64, "constructor_program")), reg(c, c->unit));
                MIR_reg_t instance = em_call_3(&c->em, "mvp_lmd_object_from_constructor", MIR_T_I64,
                    MIR_T_I64, reg(c, constructor.reg), MIR_T_P, integer(c, 0), MIR_T_I64, integer(c, 1), true);
                check_error(c, instance);
                branch(c, MIR_BEQ, slow, reg(c, instance), integer(c, ITEM_JS_UNDEFINED));
                boxed(c, instance, K_OBJECT);
                int index = 0;
                FOR_EACH_MAP_FIELD(layout->blueprint, field) {
                    AstNode* seed = layout->initializers[index++];
                    LmdValue value = boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
                    if (seed->node_type == AST_NODE_LITERAL) value = box(c, expression(c, seed));
                    else {
                        int ai = 0;
                        for (AstNode* formal = ordinary->ast->params; formal; formal = formal->next, ai++)
                            if (((AstIdentNode*)seed)->entry == js_ast_parameter_binding_identifier(formal)->entry && ai < count)
                                value = values[ai];
                    }
                    MIR_reg_t data = em_load_at(&c->em, instance, LAMBDA_GC_OFF_MAP_DATA, MIR_T_I64, "constructor_data");
                    // admitted initializers cannot observe the receiver or call guest code between stores.
                    em_call_3(&c->em, "map_field_store", MIR_T_I64, MIR_T_P,
                        reg(c, op(c, MIR_ADD, reg(c, data), integer(c, field->byte_offset))),
                        MIR_T_I64, reg(c, value.reg), MIR_T_I64, integer(c, LMD_TYPE_ANY), true);
                }
                move(c, joined, reg(c, instance)); jump(c, done); put_label(c, slow);
                LmdCallCapture capture = {constructor, values}; capture.new_target = constructor;
                move(c, joined, reg(c, ::call(c, call, &capture).reg)); put_label(c, done);
                return boxed(c, joined, K_OBJECT);
            }
            MvpLmdClass* cls = class_plan(c->program, NULL, b);
            LmdFunction* initializer = cls && cls->reusable_layout
                ? (LmdFunction*)c->program->functions->data[cls->constructor_id] : NULL;
            LmdInlineBody body = {};
            // expanded constructor proofs reuse class metadata without creating new per-site caches (D7.4.1).
            if (initializer && constructor_layout_reusable(c->program, initializer->ast->body) &&
                    inline_body(c, initializer, &body, true, true)) {
                LmdValue* values = call_arguments(c, call, false);
                int count = ast_linked_node_count(call->arguments);
                LmdObjectPlan* native_plan = c->inlining && c->inlining->region && count
                    ? scalar_constructor_plan(c->program, n, values) : NULL;
                if (native_plan) {
                    arraylist_append(c->program->objects, native_plan);
                    MIR_label_t slow = label(c), done = label(c);
                    MIR_reg_t joined = em_new_reg(&c->em, "native_constructed", MIR_T_I64);
                    MIR_reg_t class_values = em_load_at(&c->em, relocated_constant(c, (uint64_t)&cls->values),
                        0, MIR_T_I64, "class_values");
                    branch(c, MIR_BNE, slow, reg(c, constructor.reg), reg(c, em_load_at(&c->em,
                        class_values, 0, MIR_T_I64, "class_constructor")));
                    MIR_reg_t instance = em_call_2(&c->em, "mvp_lmd_object_new", MIR_T_I64,
                        MIR_T_P, reg(c, planned_shape(c, native_plan)), MIR_T_I64, integer(c, 0), true);
                    check_error(c, instance); LmdValue owner = boxed(c, instance, K_OBJECT);
                    int field_index = 0;
                    FOR_EACH_MAP_FIELD(native_plan->blueprint, field) {
                        AstNode* seed = native_plan->initializers[field_index++];
                        LmdValue value = {};
                        int ai = 0;
                        for (AstNode* argument = call->arguments; argument; argument = argument->next, ai++)
                            if (argument == seed) { value = values[ai]; break; }
                        if (!value.reg) value = expression(c, seed);
                        LmdReference ref = {}; ref.owner = owner; ref.plan = native_plan; ref.field = field;
                        // forwarding constructors cannot observe the fresh receiver before these stores.
                        if (!field_write(c, ref, value, slow, true))
                            mvp_lmd_program_diagnostic(c->program, n, "native constructor field mismatch");
                    }
                    move(c, joined, reg(c, instance)); jump(c, done); put_label(c, slow);
                    for (int i = 0; i < count; i++) values[i] = box(c, values[i]);
                    LmdCallCapture capture = {constructor, values}; capture.new_target = constructor;
                    move(c, joined, reg(c, ::call(c, call, &capture).reg)); put_label(c, done);
                    return boxed(c, joined, K_OBJECT);
                }
                MIR_label_t slow = label(c), done = label(c), unchanged = label(c);
                MIR_reg_t joined = em_new_reg(&c->em, "constructed", MIR_T_I64);
                MIR_reg_t shape_slot = relocated_constant(c, (uint64_t)&cls->allocation_shape);
                MIR_reg_t shape = em_load_at(&c->em, shape_slot, 0, MIR_T_I64, "allocation_shape");
                // the first ordinary construction supplies a completed, shared layout.
                branch(c, MIR_BEQ, slow, reg(c, shape), integer(c, 0));
                // program slots are installed at execution entry, after MIR generation.
                MIR_reg_t class_values = em_load_at(&c->em, relocated_constant(c, (uint64_t)&cls->values),
                    0, MIR_T_I64, "class_values");
                branch(c, MIR_BNE, slow, reg(c, constructor.reg), reg(c, em_load_at(&c->em,
                    class_values, 0, MIR_T_I64, "class_constructor")));
                MIR_reg_t instance = em_call_2(&c->em, "mvp_lmd_object_new", MIR_T_I64,
                    MIR_T_P, reg(c, shape), MIR_T_I64, integer(c, 0), true);
                check_error(c, instance); boxed(c, instance, K_OBJECT);
                LmdInlineFrame frame = {}; frame.parent = c->inlining; frame.function = initializer;
                frame.self = constructor.reg; frame.receiver = instance;
                bool guarded = false;
                inline_call_body(c, frame, body, call->arguments, values, count, slow, &guarded);
                MIR_reg_t completed = em_load_at(&c->em, instance, LAMBDA_GC_OFF_MAP_TYPE, MIR_T_I64, "completed_shape");
                MIR_reg_t shared = op(c, MIR_OR,
                    reg(c, em_load_at(&c->em, completed, (char*)&cls->shape.is_shared_constructor_shape - (char*)&cls->shape,
                        MIR_T_U8, "constructor_shape")),
                    reg(c, em_load_at(&c->em, completed, (char*)&cls->shape.is_transition_shared_shape - (char*)&cls->shape,
                        MIR_T_U8, "transition_shape")));
                branch_truth(c, unchanged, shared, false);
                em_store_at(&c->em, shape_slot, 0, MIR_T_I64, completed);
                put_label(c, unchanged); move(c, joined, reg(c, instance)); jump(c, done);
                put_label(c, slow);
                for (int i = 0; i < count; i++) values[i] = box(c, values[i]);
                LmdCallCapture capture = {constructor, values}; capture.new_target = constructor;
                move(c, joined, reg(c, ::call(c, call, &capture).reg)); put_label(c, done);
                return boxed(c, joined, K_OBJECT);
            }
            LmdCallCapture capture = {constructor, call->interp_has_spread_args ? NULL : call_arguments(c, call, true)};
            capture.new_target = constructor;
            return ::call(c, call, &capture);
        }
        LmdValue* args = call_arguments(c, call, false);
        if (b && b->intrinsic >= I_INT32_ARRAY && b->intrinsic <= I_FLOAT64_ARRAY) {
            // ToIndex truncates fractions and maps NaN/undefined to zero before checking range.
            MIR_reg_t requested = to_number(c, call->arguments ? args[0] : number(c, 0));
            mem_free(args);
            MIR_reg_t d = em_call_1(&c->em, "trunc", MIR_T_D, MIR_T_D, reg(c, requested), true);
            MIR_reg_t length = constant(c, 0);
            MIR_label_t allocate = label(c), invalid = label(c), memory = label(c), done = label(c);
            branch_truth(c, allocate, op(c, MIR_DEQ, reg(c, d), reg(c, d)), false);
            move(c, length, reg(c, integer_lane(c, d, 0, INT53_MAX, invalid, false)));
            put_label(c, allocate);
            MIR_reg_t array = em_call_2(&c->em, "array_num_new", MIR_T_P, MIR_T_I64,
                integer(c, typed_lanes[b->intrinsic - I_INT32_ARRAY]), MIR_T_I64, reg(c, length), true);
            LmdValue owner = boxed(c, array, K_TYPED_ARRAY);
            branch_truth(c, memory, array, false);
            // shared allocation keeps a zero length header on buffer allocation failure.
            branch(c, MIR_BNE, memory, reg(c, length), reg(c, em_load_at(&c->em, array,
                LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "allocated_length")));
            jump(c, done);
            put_label(c, invalid); fail(c, LMD_MVP_RANGE, n);
            put_label(c, memory); fail(c, LMD_MVP_MEMORY, n);
            put_label(c, done); return owner;
        }
        mem_free(args);
        if (!b || b->intrinsic != 4 || call->arguments) { fail(c, LMD_MVP_CAPABILITY, n); return boxed(c, constant(c, ITEM_JS_UNDEFINED)); }
        MIR_reg_t map = em_call_2(&c->em, "mvp_lmd_object_new", MIR_T_I64,
            MIR_T_P, relocated(c, (uint64_t)c->program->roots[1]), MIR_T_I64, integer(c, 1), true);
        check_error(c, map); return boxed(c, map, K_MAP);
    }
    case AST_NODE_MAP: case AST_NODE_OBJECT_LITERAL: {
        LmdObjectPlan* plan = object_plan(c->program, n);
        if (plan && plan->scalar_binding) {
            int index = 0;
            for (AstNode* e = ((AstMapNode*)n)->properties; e; e = e->next) {
                LmdValue value = expression(c, ((AstPropertyNode*)e)->value);
                // each initializer still runs once, in order; retain borrowed scalar storage precisely.
                scalar_field_write(c, &plan->scalar_fields[index++], value);
            }
            return boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
        }
        // a fixed-key fresh literal cannot escape through its initializers; root child snapshots first.
        int count = plan ? plan->blueprint->length : 0, index = 0;
        LmdValue* values = count ? (LmdValue*)mem_calloc(count, sizeof(LmdValue), MEM_CAT_TEMP) : NULL;
        if (values) for (AstNode* e = ((AstMapNode*)n)->properties; e; e = e->next)
            values[index++] = expression(c, ((AstPropertyNode*)e)->value);
        MIR_reg_t shape = plan ? planned_shape(c, plan) : relocated_constant(c, (uint64_t)c->program->roots[0]);
        MIR_reg_t object = em_call_2(&c->em, "mvp_lmd_object_new", MIR_T_I64,
            MIR_T_P, reg(c, shape), MIR_T_I64, integer(c, 0), true);
        check_error(c, object); LmdValue owner = boxed(c, object, K_OBJECT);
        index = 0;
        bool fresh = true;
        for (AstNode* e = ((AstMapNode*)n)->properties; e; e = e->next) {
            if (e->node_type == AST_NODE_SPREAD) {
                LmdValue source = box(c, expression(c, ((AstSpreadNode*)e)->argument));
                MIR_reg_t copied = em_call_4(&c->em, "mvp_lmd_object_copy", MIR_T_I64,
                    MIR_T_I64, reg(c, object), MIR_T_I64, reg(c, source.reg), MIR_T_I64, integer(c, 0),
                    MIR_T_I64, integer(c, ITEM_NULL), true);
                check_error(c, copied); fresh = false; continue;
            }
            AstPropertyNode* prop = (AstPropertyNode*)e;
            String* spelling = !prop->computed && prop->key->node_type == AST_NODE_IDENT
                ? name_pool_create_string(c->program->frontend->name_pool, ((AstIdentNode*)prop->key)->name) : NULL;
            LmdValue name = spelling ? boxed(c, relocated_constant(c, s2it(spelling)), K_STRING)
                : canonical_key(c, expression(c, prop->key));
            bool proto_literal = js_ast_property_is_proto_setter(prop);
            bool anonymous_class = prop->value && prop->value->node_type == AST_NODE_CLASS_EXPR &&
                !((AstClassNode*)prop->value)->name;
            LmdValue value = values ? values[index++] : anonymous_class
                ? class_expression(c, (AstClassNode*)prop->value, proto_literal ? 0 : name.reg) : expression(c, prop->value);
            LmdFunction* method = prop->method || prop->is_getter || prop->is_setter ? function(c->program, prop->value) : NULL;
            if (method && method->object_home) {
                int slot = function_capture_count(method);
                MIR_reg_t env = em_load_at(&c->em, box(c, value).reg, offsetof(Function, closure_env), MIR_T_I64, "method_environment");
                // bind after literal allocation; repeated evaluations retain distinct live home objects.
                em_store_at(&c->em, env, slot * sizeof(Item), MIR_T_I64, object);
            }
            if (proto_literal) {
                LmdValue parent = box(c, value);
                MIR_label_t ignored = label(c), accepted = label(c);
                MIR_reg_t kind = tag(c, parent);
                for (int type : {LMD_TYPE_MAP, LMD_TYPE_ARRAY, LMD_TYPE_FUNC, LMD_TYPE_NULL})
                    branch(c, MIR_BEQ, accepted, reg(c, kind), integer(c, type));
                jump(c, ignored); put_label(c, accepted);
                MIR_reg_t set = em_call_2(&c->em, "mvp_lmd_set_prototype", MIR_T_I64,
                    MIR_T_I64, reg(c, object), MIR_T_I64, reg(c, parent.reg), true);
                check_error(c, set); put_label(c, ignored); fresh = false; continue;
            }
            bool anonymous_function = prop->value &&
                (prop->value->node_type == AST_NODE_FUNC_EXPR || prop->value->node_type == AST_NODE_ARROW_FUNC) &&
                !((AstFuncNode*)prop->value)->name;
            if ((prop->method || prop->is_getter || prop->is_setter || anonymous_function) &&
                    (prop->computed || !property_spelling(prop->key, false)))
                check_error(c, em_call_3(&c->em, "mvp_lmd_function_set_name", MIR_T_I64,
                    MIR_T_I64, reg(c, box(c, value).reg), MIR_T_I64, reg(c, name.reg),
                    MIR_T_I64, integer(c, prop->is_getter ? 1 : prop->is_setter ? 2 : 0), true));
            if (prop->is_getter || prop->is_setter) {
                MIR_reg_t defined = em_call_4(&c->em, "mvp_lmd_define_accessor", MIR_T_I64,
                    MIR_T_I64, reg(c, object), MIR_T_I64, reg(c, name.reg),
                    MIR_T_I64, reg(c, box(c, value).reg), MIR_T_I64, integer(c, prop->is_setter ? 1 : 0), true);
                check_error(c, defined); fresh = false; continue;
            }
            MIR_label_t miss = label(c), done = label(c);
            ShapeEntry* field = plan && spelling ? typemap_hash_lookup(plan->blueprint, spelling->chars, spelling->len) : NULL;
            // all initializers ran before allocation; only a prior fallback can have reshaped this owner.
            bool preserved = false;
            bool written = field && field_write(c, {NULL, owner, 0, true, 0, name.reg, plan, field}, value, miss,
                fresh, &preserved);
            // a proven fresh store cannot reach the fallback; omitting it bounds literal SSA/root traffic.
            if (written && fresh && preserved) continue;
            if (written) jump(c, done);
            fresh &= preserved;
            put_label(c, miss);
            MIR_reg_t stored = property_access(c, LMD_PROP_CREATE_DATA, owner.reg, name.reg,
                box(c, value).reg, NULL, false, NULL, true);
            check_error(c, stored); put_label(c, done);
        }
        mem_free(values); return owner;
    }
    case AST_NODE_ARRAY: {
        AstArrayNode* a = (AstArrayNode*)n;
        uint64_t literal_nodes = 0;
        bool composite = false;
        bool passive = a->length && passive_array_literal(n, &literal_nodes, &composite);
        // nested allocations share the constructor expansion budget; tiny graphs keep inline stores.
        if (passive && composite && literal_nodes > MVP_LMD_INLINE_ALLOCATION_NODE_BUDGET) {
            // cold nested literal graphs need one materializer call, not MIR for every scalar and child array.
            auto* recipe = (JsStaticLiteralRecipe*)pool_calloc(c->program->frontend->pool, sizeof(JsStaticLiteralRecipe));
            if (!recipe || !build_array_recipe(c->program, n, recipe)) {
                mvp_lmd_program_diagnostic(c->program, n, "literal recipe allocation failed");
                return boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
            }
            MIR_reg_t result = em_call_1(&c->em, "mvp_lmd_array_from_recipe", MIR_T_I64,
                MIR_T_P, relocated(c, (uint64_t)recipe), true);
            check_error(c, result);
            return boxed(c, result, K_ARRAY);
        }
        MIR_reg_t result = em_call_0(&c->em, "array", MIR_T_P, false);
        root_value(c, result, JIT_VALUE_RAW_GC_POINTER);
        MIR_reg_t reserved = em_call_2(&c->em, "array_reserve_append_slots", MIR_T_I64,
            MIR_T_P, reg(c, result), MIR_T_I64, integer(c, (uint64_t)a->length * 2), true);
        MIR_label_t ok = label(c); branch_truth(c, ok, reserved); fail(c, LMD_MVP_MEMORY, n); put_label(c, ok);
        if (passive && !composite && a->length >= MVP_LMD_COMPACT_REGISTER_BUDGET) {
            Item* items = (Item*)pool_alloc(c->program->frontend->pool, (size_t)a->length * sizeof(Item));
            if (!items) { mvp_lmd_program_diagnostic(c->program, n, "literal table allocation failed"); return boxed(c, result, K_ARRAY); }
            uint32_t index = 0;
            for (AstNode* child = a->item; child; child = child->next, index++)
                items[index].item = passive_literal_item(child);
            em_call_void_4(&c->em, "array_copy_owned_items", MIR_T_P, reg(c, result),
                MIR_T_I64, integer(c, 0), MIR_T_P, relocated(c, (uint64_t)items),
                MIR_T_I64, integer(c, a->length), true);
            em_store_at(&c->em, result, LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, constant(c, a->length));
            return boxed(c, result, K_ARRAY);
        }
        uint32_t i = 0; bool spread = false;
        for (AstNode* e = a->item; e; e = e->next, i++) {
            if (e->node_type == AST_NODE_SPREAD) {
                MIR_reg_t completed;
                if (c->program->iterators) {
                    LmdValue source = box(c, expression(c, ((AstSpreadNode*)e)->argument));
                    completed = em_call_5(&c->em, "mvp_lmd_iterator_collect", MIR_T_I64,
                        MIR_T_P, reg(c, c->unit), MIR_T_I64, reg(c, result), MIR_T_I64, reg(c, source.reg),
                        MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), true);
                } else {
                    int projection; MIR_reg_t selected;
                    LmdValue source = iterable_source(c, ((AstSpreadNode*)e)->argument, projection, selected);
                    completed = em_call_3(&c->em, "mvp_lmd_array_spread", MIR_T_I64,
                        MIR_T_I64, reg(c, result), MIR_T_I64, reg(c, source.reg),
                        MIR_T_I64, selected ? reg(c, selected) : integer(c, projection), true);
                }
                check_error(c, completed); spread = true;
            } else {
                // Elisions occupy an absent slot, using the existing hole representation.
                LmdValue value = e->node_type == AST_NODE_NULL ? boxed(c, constant(c, ITEM_JS_DELETED_SENTINEL)) : expression(c, e);
                MIR_reg_t index = spread ? em_load_at(&c->em, result, LAMBDA_GC_OFF_LIST_LENGTH,
                    MIR_T_I64, "spread_length") : constant(c, i);
                // fresh literal slots use CreateDataProperty, so inherited setters cannot observe them.
                array_index_write(c, {NULL, boxed(c, result, K_ARRAY), index, !spread, i}, value, true, a->length);
            }
        }
        return boxed(c, result, K_ARRAY);
    }
    default: mvp_lmd_program_diagnostic(c->program, n, "expression outside MVP scope");
        return boxed(c, constant(c, ITEM_JS_UNDEFINED), K_UNDEFINED);
    }
}

static void initialize_capture(LmdCompiler* c, LmdBinding* b, bool copy) {
    LmdValue previous = copy ? stable_item(c, binding_item(c, b)) : boxed(c, constant(c, ITEM_JS_TDZ));
    MIR_reg_t cell = em_call_1(&c->em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64, integer(c, 1), true);
    check_error(c, cell); move(c, b->reg, reg(c, cell));
    if (!b->owner->id && b->entry->scope == ((AstScript*)c->program->frontend->ast_root)->global_vars)
        em_store_at(&c->em, module_slots(c), b->slot * sizeof(Item), MIR_T_I64, cell);
    write_binding(c, b, previous, b->entry->node, true);
}
static void eval_scope_enter(LmdCompiler* c, NameScope* scope, bool clone = false,
        int role = JS_INTERP_ENV_ORDINARY, bool private_record = false) {
    if (!c->function->eval_environment || (!scope && !private_record && role != JS_INTERP_ENV_WITH_OBJECT) ||
            (!clone && !private_record && role == JS_INTERP_ENV_ORDINARY && scope == c->eval_scope)) return;
    MIR_reg_t outer = clone ? em_load_at(&c->em, c->eval_env, offsetof(JsInterpEnv, outer), MIR_T_I64, "eval_outer")
        : c->eval_env ? c->eval_env : constant(c, 0);
    if (!c->function->id && scope == ((AstScript*)c->program->frontend->ast_root)->global_vars)
        role = c->program->source_module ? JS_INTERP_ENV_MODULE : JS_INTERP_ENV_GLOBAL_OBJECT;
    bool activation = c->function->ast && scope == c->function->ast->vars && role != JS_INTERP_ENV_BODY_VARS;
    int flags = JS_INTERP_CELL_ALL;
    if (activation && c->function->arguments_binding) flags |= JS_INTERP_CELL_ARGUMENTS;
    if (activation && c->function->ast->node_type != AST_NODE_ARROW_FUNC) flags |= JS_INTERP_CELL_THIS;
    MIR_reg_t env = em_call_4(&c->em, "mvp_lmd_dynamic_environment", MIR_T_P,
        MIR_T_P, reg(c, c->unit), MIR_T_P, relocated(c, (uint64_t)scope),
        MIR_T_P, reg(c, outer), MIR_T_I64, integer(c, flags | (role << 8)), true);
    root_value(c, env, JIT_VALUE_RAW_GC_POINTER);
    MIR_label_t allocated = label(c); branch_truth(c, allocated, env);
    fail(c, LMD_MVP_MEMORY, NULL); put_label(c, allocated);
    if (role == JS_INTERP_ENV_MODULE) {
        MIR_reg_t module = em_load_at(&c->em, c->unit, offsetof(MvpLmdProgram, source_module), MIR_T_I64, "eval_source_module");
        em_store_at(&c->em, env, offsetof(JsInterpEnv, source_module), MIR_T_I64, module);
    }
    for (NameEntry* entry = scope ? scope->first : NULL; entry; entry = entry->next) {
        if ((role == JS_INTERP_ENV_PARAMETERS && !entry->is_parameter) ||
                (role == JS_INTERP_ENV_BODY_VARS && !entry->is_js_body_var)) continue;
        LmdBinding* b = binding(c->program, entry);
        if (!b || !b->captured || b->reflected_global || b->intrinsic || b->module_cell) continue;
        em_store_at(&c->em, env, offsetof(JsInterpEnv, slots) + entry->slot * sizeof(Item),
            MIR_T_I64, binding_cell(c, b));
    }
    if (activation) {
        em_store_at(&c->em, env, offsetof(JsInterpEnv, function_node), MIR_T_I64, relocated_constant(c, (uint64_t)c->function->ast));
        if (flags & JS_INTERP_CELL_THIS) {
            em_store_at(&c->em, env, offsetof(JsInterpEnv, has_lexical_this), MIR_T_U8, constant(c, 1));
            em_store_at(&c->em, env, offsetof(JsInterpEnv, lexical_this), MIR_T_I64, c->receiver_cell);
        }
        if (flags & JS_INTERP_CELL_ARGUMENTS)
            em_store_at(&c->em, env, offsetof(JsInterpEnv, arguments_object), MIR_T_I64,
                binding_cell(c, c->function->arguments_binding));
        if (c->function->home && c->function->id == c->function->home->constructor_id)
            em_store_at(&c->em, env, offsetof(JsInterpEnv, private_home_class), MIR_T_I64, c->self);
    }
    if (clone) move(c, c->eval_env, reg(c, env));
    else { c->eval_env = env; c->eval_scope = scope; }
}
static void clone_loop_bindings(LmdCompiler* c, NameScope* scope) {
    for (NameEntry* e = scope ? scope->first : NULL; e; e = e->next) {
        LmdBinding* b = binding(c->program, e);
        if (b && b->captured && e->is_lexical && !e->is_const) initialize_capture(c, b, true);
    }
    if (c->function->eval_environment && scope && scope == c->eval_scope) eval_scope_enter(c, scope, true);
}
static void scope_capture_initialize(LmdCompiler* c, NameScope* scope, bool body_variables = false) {
    // install all cells before creating hoisted closures that can reference later declarations.
    for (NameEntry* e = scope ? scope->first : NULL; e; e = e->next) {
        LmdBinding* b = binding(c->program, e);
        // a body var gets its own cell; default closures keep the original parameter cell.
        bool copy_parameter = !c->function->eval_environment && c->function->parameter_expressions &&
            c->function->ast && scope == c->function->ast->vars && e->is_parameter && e->is_js_body_var;
        bool allocate = (body_variables ? e->is_js_body_var : !e->is_parameter) || copy_parameter;
        if (b && b->owner == c->function && b != c->function->arguments_binding && b->captured && allocate)
            initialize_capture(c, b, copy_parameter);
    }
}
static void scope_initialize(LmdCompiler* c, NameScope* scope, bool captures = true) {
    if (captures) { scope_capture_initialize(c, scope); eval_scope_enter(c, scope); }
    bool projected_body = c->function->eval_environment && c->function->parameter_expressions &&
        c->function->ast && scope == c->function->ast->vars;
    for (NameEntry* e = scope ? scope->first : NULL; e; e = e->next) {
        LmdBinding* b = binding(c->program, e);
        bool hoisted = b && b->target && e->node && e->node->node_type == AST_NODE_FUNC &&
            b->target->ast->entry == e && !e->is_annex_b_companion;
        if (!b || (b->owner != c->function && !inline_slot(c, b)) ||
                (projected_body ? !e->is_js_body_var : e->is_parameter && !hoisted) || b->native || b->intrinsic) continue;
        if (b == c->function->arguments_binding || b->module_import || b->ast_capture) continue;
        if (!b->reflected_global && b->shape_hint && b->shape_hint->scalar_binding == b) continue;
        LmdScalarField* local = inline_slot(c, b);
        if (local && !is_boxed(local->value)) continue;
        if (e->is_function_name_binding) {
            write_binding(c, b, boxed(c, c->self, K_FUNCTION), e->node, true);
        } else if (hoisted) {
            if (b->observed || b->assigned || b->target->captures || b->target->lexical_receiver || b->target->ast->is_generator || b->target->ast->is_async)
                write_binding(c, b, new_function(c, b->target), e->node, true);
        } else if (!projected_body && b == c->function->body_arguments_binding) {
            write_binding(c, b, boxed(c, binding_item(c, c->function->arguments_binding), K_OBJECT), e->node, true);
        } else if (!projected_body && !b->reflected_global)
            write_binding(c, b, boxed(c, constant(c, e->is_lexical ? ITEM_JS_TDZ : ITEM_JS_UNDEFINED)), e->node, true);
    }
}
extern "C" Item mvp_lmd_private_names_initialize(MvpLmdProgram* program,
        const LmdPrivateNameInit* names, int64_t count) {
    // the registered module slab owns every result; spellings belong to the retained frontend pool.
    for (int64_t i = 0; i < count; i++) {
        Item name = mvp_lmd_private_element(ItemNull, Item{.item = s2it(names[i].spelling)},
            Item{.item = ITEM_JS_UNDEFINED}, LMD_PRIVATE_NAME);
        if (item_is_error(name)) return name;
        owned_item_slot_store(program->slots, program->slot_count, names[i].slot, name);
    }
    return ItemNull;
}
static LmdValue class_expression(LmdCompiler* c, AstClassNode* ast, MIR_reg_t inferred_name) {
    MIR_reg_t saved_eval = c->eval_env; NameScope* saved_scope = c->eval_scope;
    MvpLmdClass* cls = class_plan(c->program, ast);
    bool saved_strict = c->strict;
    if (cls->eval_environment) c->strict = true;
    AstNode* site = (AstNode*)ast;
    LmdBinding* inner = binding(c->program, ast->entry);
    // eval exposure can capture the inner name even for a statically planned class.
    if (cls->dynamic || (inner && inner->captured))
        scope_initialize(c, ((JsClassNode*)ast)->expression_scope);
    else if (inner) write_binding(c, inner, boxed(c, constant(c, ITEM_JS_TDZ)), site, true);
    LmdValue base = box(c, expression(c, ast->superclass));
    auto passive_private = [site](LmdBinding* binding) {
        return binding->private_name && !binding->captured && !binding->owner->id && binding->entry->node == site;
    };
    int passive_count = 0;
    if (cls->has_private_names && !c->function->id && !c->inlining)
        for (int i = 0; i < c->program->bindings->length; i++) {
            LmdBinding* binding = (LmdBinding*)c->program->bindings->data[i];
            if (passive_private(binding))
                passive_count++;
        }
    bool bulk_private = passive_count >= MVP_LMD_COMPACT_REGISTER_BUDGET;
    if (bulk_private) {
        auto* names = (LmdPrivateNameInit*)pool_calloc(c->program->frontend->pool,
            passive_count * sizeof(LmdPrivateNameInit));
        if (!names) { mvp_lmd_program_diagnostic(c->program, site, "private name initialization plan"); return expression(c, NULL); }
        int index = 0;
        for (int i = 0; i < c->program->bindings->length; i++) {
            LmdBinding* binding = (LmdBinding*)c->program->bindings->data[i];
            if (passive_private(binding))
                names[index++] = {binding->entry->name, binding->slot};
        }
        check_error(c, em_call_3(&c->em, "mvp_lmd_private_names_initialize", MIR_T_I64,
            MIR_T_P, reg(c, c->unit), MIR_T_P, relocated(c, (uint64_t)names),
            MIR_T_I64, integer(c, passive_count), true));
        if (!cls->eval_environment && cls->field_count) {
            auto* slots = (uint32_t*)pool_calloc(c->program->frontend->pool, cls->field_count * sizeof(uint32_t));
            if (!slots) { mvp_lmd_program_diagnostic(c->program, site, "private field key plan"); return expression(c, NULL); }
            uint32_t fields = 0;
            bool passive = true;
            for (AstNode* member = ((AstBlockNode*)ast->body)->statements; member; member = member->next) {
                auto* field = member->node_type == AST_NODE_FIELD ? (AstClassFieldNode*)member : NULL;
                if (!field || !field->is_private || field->is_static || field->computed || field->value) { passive = false; break; }
                auto* key = (AstIdentNode*)field->key;
                LmdBinding* binding = private_binding(c->program, site, key->name);
                if (!binding || !passive_private(binding)) { passive = false; break; }
                slots[fields++] = binding->slot;
            }
            // no computed keys, methods or initializers can observe the intermediate metadata.
            if (passive && fields == cls->field_count) cls->private_field_slots = slots;
        }
    }
    if (cls->has_private_names) for (int i = 0; i < c->program->bindings->length; i++) {
        LmdBinding* binding = (LmdBinding*)c->program->bindings->data[i];
        if (!binding->private_name || binding->entry->node != site) continue;
        if (bulk_private && passive_private(binding)) continue;
        // only actual method/eval captures need cells; passive names use the existing owned binding slot.
        if (binding->captured) initialize_capture(c, binding, false);
        MIR_reg_t key = em_call_4(&c->em, "mvp_lmd_private_element", MIR_T_I64,
            MIR_T_I64, integer(c, ITEM_NULL), MIR_T_I64, relocated(c, s2it(binding->entry->name)),
            MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), MIR_T_I64, integer(c, LMD_PRIVATE_NAME), true);
        check_error(c, key); write_binding(c, binding, boxed(c, key, K_STRING), site, true);
    }
    if (cls->eval_environment) {
        // private names start after heritage; the inner class name stays in its earlier TDZ record.
        eval_scope_enter(c, NULL, false, JS_INTERP_ENV_ORDINARY, true);
        MIR_reg_t pairs = em_call_1(&c->em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64, integer(c, 0), true);
        check_error(c, pairs); LmdValue bindings = boxed(c, pairs, K_ARRAY);
        em_store_at(&c->em, c->eval_env, offsetof(JsInterpEnv, private_bindings), MIR_T_I64, pairs);
        int index = 0;
        for (int i = 0; i < c->program->bindings->length; i++) {
            LmdBinding* binding = (LmdBinding*)c->program->bindings->data[i];
            if (!binding->private_name || binding->entry->node != site) continue;
            array_index_write(c, {NULL, bindings, constant(c, index++)},
                boxed(c, relocated_constant(c, s2it(binding->entry->name)), K_STRING), true);
            array_index_write(c, {NULL, bindings, constant(c, index++)},
                boxed(c, binding_item(c, binding), K_STRING), true);
        }
    }
    LmdValue constructor = cls->dynamic && cls->constructor_id >= 0 ?
        new_function(c, (LmdFunction*)c->program->functions->data[cls->constructor_id]) : boxed(c, constant(c, ITEM_NULL));
    MIR_reg_t created = em_call_3(&c->em, "mvp_lmd_class_new", MIR_T_I64,
        MIR_T_P, relocated(c, (uint64_t)cls), MIR_T_I64, reg(c, base.reg), MIR_T_I64, reg(c, constructor.reg), true);
    check_error(c, created); LmdValue result = boxed(c, created, K_FUNCTION);
    if (cls->eval_environment)
        em_store_at(&c->em, c->eval_env, offsetof(JsInterpEnv, private_home_class), MIR_T_I64, created);
    MIR_reg_t metadata = cls->dynamic ? em_load_at(&c->em, created, LMD_CALLABLE_HOME_OFFSET, MIR_T_I64, "class_metadata") : 0;
    MIR_reg_t values = cls->dynamic ? em_load_at(&c->em, metadata, LMD_CLASS_VALUES_OFFSET, MIR_T_I64, "class_values") : 0;
    MIR_reg_t keys = cls->dynamic ? em_load_at(&c->em, metadata, LMD_CLASS_FIELD_KEYS_OFFSET, MIR_T_I64, "class_field_keys") : 0;
    MIR_reg_t initializers = cls->dynamic ? em_load_at(&c->em, metadata, LMD_CLASS_INITIALIZERS_OFFSET, MIR_T_I64, "class_initializers") : 0;
    if (!ast->name) {
        MIR_reg_t name = inferred_name ? inferred_name : named_evaluation_key(c, site);
        if (name) check_error(c, em_call_3(&c->em, "mvp_lmd_function_set_name", MIR_T_I64,
            MIR_T_I64, reg(c, created), MIR_T_I64, reg(c, name), MIR_T_I64, integer(c, 0), true));
    }
    uint32_t field_index = 0, initializer_index = 0;
    if (cls->dynamic && !cls->private_field_slots) for (AstNode* member = ((AstBlockNode*)ast->body)->statements; member; member = member->next) {
        if (member->node_type == JS_AST_NODE_STATIC_BLOCK) continue;
        bool field = member->node_type == AST_NODE_FIELD;
        AstMethodNode* method = field ? NULL : (AstMethodNode*)member;
        if (method && method->kind == AstMethodNode::JS_METHOD_CONSTRUCTOR) continue;
        AstClassFieldNode* definition = field ? (AstClassFieldNode*)member : NULL;
        bool computed, statics;
        AstNode* key_node = js_ast_class_element_key(member, &computed, &statics);
        LmdBinding* private_name = !computed && key_node->node_type == AST_NODE_IDENT ?
            private_binding(c->program, site, ((AstIdentNode*)key_node)->name) : NULL;
        LmdValue key = !computed && key_node->node_type == AST_NODE_IDENT ?
            boxed(c, relocated_constant(c, s2it(((AstIdentNode*)key_node)->name)), K_STRING) : canonical_key(c, expression(c, key_node));
        if (private_name) key = boxed(c, binding_item(c, private_name), K_STRING);
        if (field) {
            em_store_at(&c->em, keys, field_index++ * sizeof(Item), MIR_T_I64, key.reg);
            if (!statics) {
                AstNode* initializer = definition->value ? (AstNode*)js_script_field_initializer_ensure(c->program->frontend, definition) : NULL;
                LmdValue value = initializer ? new_function(c, function(c->program, initializer), created) : expression(c, NULL);
                em_store_at(&c->em, initializers, initializer_index++ * sizeof(Item), MIR_T_I64, box(c, value).reg);
            }
            continue;
        }
        LmdValue value = new_function(c, function(c->program, member), created);
        int prefix = method->kind == AstMethodNode::JS_METHOD_GET ? 1 : method->kind == AstMethodNode::JS_METHOD_SET ? 2 : 0;
        MIR_reg_t named = em_call_3(&c->em, "mvp_lmd_function_set_name", MIR_T_I64,
            MIR_T_I64, reg(c, value.reg), MIR_T_I64, reg(c, key.reg), MIR_T_I64, integer(c, prefix), true);
        check_error(c, named);
        MIR_reg_t owner = statics ? created : em_load_at(&c->em, values, sizeof(Item), MIR_T_I64, "class_prototype");
        if (private_name) {
            owner = em_load_at(&c->em, keys, (cls->field_count + (statics ? 1 : 0)) * sizeof(Item), MIR_T_I64, "private_methods");
        }
        MIR_reg_t defined = prefix ? em_call_4(&c->em, "mvp_lmd_define_accessor", MIR_T_I64,
            MIR_T_I64, reg(c, owner), MIR_T_I64, reg(c, key.reg), MIR_T_I64, reg(c, value.reg),
            MIR_T_I64, integer(c, (JSPD_NON_ENUMERABLE << 8) | (prefix == 2)), true) : private_name ?
            em_call_4(&c->em, "mvp_lmd_private_element", MIR_T_I64,
            MIR_T_I64, reg(c, owner), MIR_T_I64, reg(c, key.reg), MIR_T_I64, reg(c, value.reg),
            MIR_T_I64, integer(c, LMD_PRIVATE_METHOD), true) :
            em_call_4(&c->em, "mvp_lmd_class_property", MIR_T_I64,
            MIR_T_I64, reg(c, owner), MIR_T_I64, reg(c, key.reg), MIR_T_I64, reg(c, value.reg),
            MIR_T_I64, integer(c, LMD_PROP_CREATE_DATA | LMD_PROP_NON_ENUMERABLE), true);
        check_error(c, defined);
    }
    // the private class binding stays in TDZ through computed keys, then initializes before static execution.
    if (inner) write_binding(c, inner, result, site, true);
    if (cls->private_method_mask & 2) check_error(c, em_call_3(&c->em, "mvp_lmd_class_initialize_instance", MIR_T_I64,
        MIR_T_I64, reg(c, created), MIR_T_I64, reg(c, created), MIR_T_I64, integer(c, 1), true));
    field_index = 0;
    if (cls->dynamic) for (AstNode* member = ((AstBlockNode*)ast->body)->statements; member; member = member->next) {
        bool block = member->node_type == JS_AST_NODE_STATIC_BLOCK;
        if (!block && member->node_type != AST_NODE_FIELD) continue;
        AstClassFieldNode* field = block ? NULL : (AstClassFieldNode*)member;
        uint32_t key_slot = field_index;
        if (field) { field_index++; if (!field->is_static) continue; }
        LmdValue value = expression(c, NULL);
        if (block || field->value) {
            AstNode* initializer = (AstNode*)js_script_field_initializer_ensure(c->program->frontend, field,
                block ? (JsStaticBlockNode*)member : NULL);
            LmdValue function_value = new_function(c, function(c->program, initializer), created);
            MIR_reg_t called = em_call_5(&c->em, "mvp_lmd_class_invoke", MIR_T_I64,
                MIR_T_I64, reg(c, function_value.reg), MIR_T_I64, reg(c, created),
                MIR_T_P, block ? integer(c, 0) : reg(c, op(c, MIR_ADD, reg(c, keys), integer(c, key_slot * sizeof(Item)))),
                MIR_T_I64, integer(c, block ? 0 : 1), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), true);
            check_error(c, called); value = stable_item(c, called);
        }
        if (!block) {
            MIR_reg_t key = em_load_at(&c->em, keys, key_slot * sizeof(Item), MIR_T_I64, "static_field_key");
            MIR_reg_t defined = field->is_private ? em_call_4(&c->em, "mvp_lmd_private_element", MIR_T_I64,
                MIR_T_I64, reg(c, created), MIR_T_I64, reg(c, key), MIR_T_I64, reg(c, box(c, value).reg),
                MIR_T_I64, integer(c, LMD_PRIVATE_ADD), true) : em_call_4(&c->em, "mvp_lmd_class_property", MIR_T_I64,
                MIR_T_I64, reg(c, created), MIR_T_I64, reg(c, key), MIR_T_I64, reg(c, box(c, value).reg),
                MIR_T_I64, integer(c, LMD_PROP_CREATE_DATA), true);
            check_error(c, defined);
        }
    }
    LmdBinding* outer = binding(c->program, ast->outer_entry);
    if (outer && outer != inner) write_binding(c, outer, result, site, true);
    c->eval_env = saved_eval; c->eval_scope = saved_scope; c->strict = saved_strict;
    return result;
}
static void statements(LmdCompiler* c, AstNode* first) {
    for (AstNode* n = first; n; n = n->next) statement(c, n);
}
static void control_completion(LmdCompiler* c) {
    // if/iteration/switch initialize their own script completion to undefined.
    if (!c->function->id && !c->inlining) move(c, c->em.frame.return_reg, integer(c, ITEM_JS_UNDEFINED));
}
struct LmdIntegerLoopPlan { LmdCompiler* compiler; LmdInlineFrame frame; bool allowed; bool floating; int nodes; };
static void integer_loop_node(AstNode* node, void* opaque) {
    if (!node) return;
    LmdIntegerLoopPlan* plan = (LmdIntegerLoopPlan*)opaque;
    if (!plan->allowed || ++plan->nodes > 96) { plan->allowed = false; return; }
    Operator operation = OPERATOR_ASSIGN;
    AstNode* target = NULL;
    AstNode* left = NULL;
    AstNode* right = NULL;
    switch (node->node_type) {
    case AST_NODE_IDENT: {
        LmdBinding* b = identifier_binding(plan->compiler->program, (AstIdentNode*)node);
        if (!b || !b->native || b->external || b->kinds != K_NUMBER || b->owner != plan->frame.function)
            { plan->allowed = false; return; }
        for (int i = 0; i < plan->frame.count; i++) if (plan->frame.bindings[i] == b) return;
        if (plan->frame.count == 32) { plan->allowed = false; return; }
        plan->frame.bindings[plan->frame.count++] = b;
        plan->floating |= !b->integer; return;
    }
    case AST_NODE_LITERAL: {
        AstLiteralNode* literal = (AstLiteralNode*)node;
        if (literal->literal_type != AST_LITERAL_NUMBER || literal->is_bigint || !finite_integer(literal->value.number_value) ||
                literal->value.number_value < 0) plan->allowed = false;
        return;
    }
    case AST_NODE_ASSIGN: {
        AstAssignNode* a = (AstAssignNode*)node;
        target = left = a->left; right = a->right;
        operation = a->op == OPERATOR_ASSIGN ? OPERATOR_ASSIGN : compound_operator(a->op); break;
    }
    case AST_NODE_UNARY: {
        AstUnaryNode* u = (AstUnaryNode*)node;
        if (u->op != OPERATOR_JS_INCREMENT && u->op != OPERATOR_JS_DECREMENT)
            { plan->allowed = false; return; }
        target = u->operand; break;
    }
    case AST_NODE_BINARY: {
        AstBinaryNode* b = (AstBinaryNode*)node;
        operation = b->op; left = b->left; right = b->right; break;
    }
    case AST_NODE_BLOCK: case AST_NODE_EXPR_STMT: case AST_NODE_IF_EXPR: case AST_NODE_NULL: break;
    default: plan->allowed = false; return;
    }
    if (target) {
        LmdBinding* b = target->node_type == AST_NODE_IDENT
            ? identifier_binding(plan->compiler->program, (AstIdentNode*)target) : NULL;
        if (!b || b->intrinsic || b->entry->is_const || b->entry->is_function_name_binding)
            { plan->allowed = false; return; }
    }
    if (operation != OPERATOR_ASSIGN) {
        MirNumericOpPlan numeric = {};
        bool equality = operation == OPERATOR_EQ || operation == OPERATOR_NE ||
            operation == OPERATOR_JS_STRICT_EQ || operation == OPERATOR_JS_STRICT_NE;
        bool comparison = em_numeric_op_plan(operation, &numeric) && numeric.is_comparison;
        if (!equality && !comparison && operation != OPERATOR_ADD && operation != OPERATOR_SUB) {
            AstLiteralNode* factor = right && right->node_type == AST_NODE_LITERAL ? (AstLiteralNode*)right : NULL;
            if (operation == OPERATOR_MUL && (!factor || factor->literal_type != AST_LITERAL_NUMBER || factor->value.number_value <= 0))
                factor = left && left->node_type == AST_NODE_LITERAL ? (AstLiteralNode*)left : NULL;
            if ((operation != OPERATOR_MUL && operation != OPERATOR_DIV && operation != OPERATOR_MOD) ||
                    !factor || factor->literal_type != AST_LITERAL_NUMBER ||
                    !finite_integer(factor->value.number_value) || factor->value.number_value < 1)
                { plan->allowed = false; return; }
            uint64_t divisor = (uint64_t)factor->value.number_value;
            if (operation == OPERATOR_DIV && (divisor & (divisor - 1)))
                { plan->allowed = false; return; }
        }
    }
    js_ast_visit_children(node, integer_loop_node, opaque);
}
static void integer_loop(LmdCompiler* c, AstLoopControlNode* node, MIR_label_t done) {
    // a catch can observe induction variables when the interrupt completion exits the loop.
    if (c->completion || c->integer_bail || node->form != LOOP_FORM_WHILE || node->init || node->update || !node->cond) return;
    LmdIntegerLoopPlan plan = {}; plan.compiler = c; plan.allowed = true;
    plan.frame.parent = c->inlining; plan.frame.function = c->inlining ? c->inlining->function : c->function;
    if (!plan.frame.function->id) return;
    integer_loop_node(node->cond, &plan); integer_loop_node(node->body, &plan);
    if (!plan.allowed || !plan.floating || !plan.frame.count) return;
    MIR_label_t slow = label(c), head = label(c), finished = label(c), bail = label(c);
    MIR_reg_t snapshots[32];
    for (int i = 0; i < plan.frame.count; i++) {
        LmdValue value = read_binding(c, plan.frame.bindings[i], (AstNode*)node);
        MIR_reg_t integer = integer_lane(c, to_number(c, value), 1, INT53_MAX, slow, true);
        plan.frame.slots[i].value = {integer, K_NUMBER, false, 0, true, finite_range(1, INT53_MAX)};
        plan.frame.slots[i].integer = true; plan.frame.slots[i].kinds = K_NUMBER;
        plan.frame.slots[i].range = finite_range(1, INT53_MAX); plan.frame.slots[i].written = true;
        snapshots[i] = em_new_reg(&c->em, "iteration_snapshot", MIR_T_I64);
    }
    LmdLoopInterrupt interrupt(c);
    c->inlining = &plan.frame; c->integer_bail = bail;
    put_label(c, head);
    interrupt.poll();
    for (int i = 0; i < plan.frame.count; i++) move(c, snapshots[i], reg(c, plan.frame.slots[i].value.reg));
    branch_condition(c, node->cond, finished, false);
    statement(c, node->body); jump(c, head);
    c->inlining = plan.frame.parent; c->integer_bail = NULL;
    put_label(c, finished);
    for (int i = 0; i < plan.frame.count; i++) if (!plan.frame.bindings[i]->entry->is_const)
        write_binding(c, plan.frame.bindings[i], plan.frame.slots[i].value, (AstNode*)node);
    jump(c, done); put_label(c, bail);
    // only local numeric writes are admitted; undo a partial iteration before the generic replay.
    for (int i = 0; i < plan.frame.count; i++) if (!plan.frame.bindings[i]->entry->is_const)
        write_binding(c, plan.frame.bindings[i],
            {snapshots[i], K_NUMBER, false, 0, true, finite_range(1, INT53_MAX)}, (AstNode*)node);
    put_label(c, slow);
}
static void loop(LmdCompiler* c, AstLoopControlNode* n, const char* name = NULL, int length = 0,
    bool initialized = false);
static void dense_array_loop_node(AstNode* node, void* opaque) {
    if (!node) return;
    LmdDenseArrayLoopPlan* plan = (LmdDenseArrayLoopPlan*)opaque;
    if (!plan->allowed || ++plan->nodes > 160) { plan->allowed = false; return; }
    MvpLmdProgram* p = plan->compiler->program;
    constexpr unsigned objects = K_ARRAY | K_OBJECT | K_MAP | K_FUNCTION | K_TYPED_ARRAY;
    auto primitive = [&](AstNode* value) {
        if (!(kind(p, value, plan->compiler->inlining) & objects)) return true;
        // the visitor guards every array receiver, including an otherwise unknown parameter's length.
        return value && (value->node_type == AST_NODE_MEMBER_EXPR || value->node_type == AST_NODE_INDEX_EXPR) &&
            named(member_spelling((AstFieldNode*)value), "length");
    };
    AstNode* written = NULL;
    switch (node->node_type) {
    case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR: {
        AstFieldNode* field = (AstFieldNode*)node;
        if (field->object->node_type != AST_NODE_IDENT || !(kind(p, field->object) & K_ARRAY) ||
                (!field->computed && !named(member_spelling(field), "length")) ||
                (field->computed && kind(p, field->property) != K_NUMBER)) { plan->allowed = false; return; }
        LmdBinding* binding = identifier_binding(p, (AstIdentNode*)field->object);
        if (!binding || binding->external || binding->captured || binding->reflected_global ||
                binding->owner != plan->compiler->function) { plan->allowed = false; return; }
        int i = 0; while (i < plan->count && plan->arrays[i] != binding) i++;
        if (i == plan->count) {
            if (i == 8) { plan->allowed = false; return; }
            plan->arrays[plan->count++] = binding;
        }
        if (field->computed) {
            plan->reads++;
            dense_array_loop_node(field->property, opaque);
        }
        return;
    }
    case AST_NODE_BINARY: {
        AstBinaryNode* binary = (AstBinaryNode*)node;
        if (binary->op != OPERATOR_JS_STRICT_EQ && binary->op != OPERATOR_JS_STRICT_NE &&
                binary->op != OPERATOR_AND && binary->op != OPERATOR_OR &&
                (!primitive(binary->left) || !primitive(binary->right))) { plan->allowed = false; return; }
        break;
    }
    case AST_NODE_ASSIGN: {
        AstAssignNode* assignment = (AstAssignNode*)node;
        if (assignment->left->node_type == AST_NODE_MEMBER_EXPR || assignment->left->node_type == AST_NODE_INDEX_EXPR) {
            AstFieldNode* field = (AstFieldNode*)assignment->left;
            AstNode* body = plan->node->body;
            if (!field->computed || assignment->op != OPERATOR_ASSIGN || !primitive(assignment->right) || !body ||
                    node->source_span.start_byte < body->source_span.start_byte ||
                    node->source_span.end_byte > body->source_span.end_byte) { plan->allowed = false; return; }
            plan->element_writes++;
            break;
        }
        if (assignment->left->node_type != AST_NODE_IDENT || !primitive(assignment->left) ||
                (assignment->op != OPERATOR_ASSIGN && !primitive(assignment->right))) { plan->allowed = false; return; }
        written = assignment->left;
        break;
    }
    case AST_NODE_VARIABLE_DECLARATOR: {
        AstDeclaratorNode* declaration = (AstDeclaratorNode*)node;
        if (!declaration->id || declaration->id->node_type != AST_NODE_IDENT ||
                !declaration->init || kind(p, declaration->init) != K_NUMBER) { plan->allowed = false; return; }
        written = declaration->id;
        break;
    }
    case AST_NODE_UNARY: {
        AstUnaryNode* unary = (AstUnaryNode*)node;
        if (unary->op == OPERATOR_JS_DELETE ||
                (unary->op != OPERATOR_NOT && unary->op != OPERATOR_JS_TYPEOF && !primitive(unary->operand)) ||
                ((unary->op == OPERATOR_JS_INCREMENT || unary->op == OPERATOR_JS_DECREMENT) &&
                 unary->operand->node_type != AST_NODE_IDENT)) { plan->allowed = false; return; }
        if (unary->op == OPERATOR_JS_INCREMENT || unary->op == OPERATOR_JS_DECREMENT) written = unary->operand;
        break;
    }
    case AST_NODE_IDENT: {
        LmdBinding* binding = identifier_binding(p, (AstIdentNode*)node);
        if (!binding || binding->captured || binding->external || binding->reflected_global)
            { plan->allowed = false; return; }
        return;
    }
    case AST_NODE_LOOP:
        if (node != (AstNode*)plan->node) plan->nested = true;
        break;
    case AST_NODE_VAR_STAM: case AST_NODE_BLOCK: case AST_NODE_IF_EXPR: case AST_NODE_CONDITIONAL_EXPR:
    case AST_NODE_EXPR_STMT: case AST_NODE_RETURN_STAM: case AST_NODE_BREAK_STAM:
    case AST_NODE_CONTINUE_STAM:
    case AST_NODE_LITERAL: case AST_NODE_NULL: break;
    default: plan->allowed = false; return;
    }
    if (written) {
        LmdBinding* binding = identifier_binding(p, (AstIdentNode*)written);
        if (!binding || !binding->native || binding->kinds != K_NUMBER || binding->captured ||
                binding->external || binding->reflected_global || binding->owner != plan->compiler->function)
            { plan->allowed = false; return; }
        AstNode* init = binding->initializer;
        bool header = init && plan->node->init &&
            init->source_span.start_byte >= plan->node->init->source_span.start_byte &&
            init->source_span.end_byte <= plan->node->init->source_span.end_byte;
        bool iteration_local = init && binding->entry->is_lexical && plan->node->body &&
            init->source_span.start_byte >= plan->node->body->source_span.start_byte &&
            init->source_span.end_byte <= plan->node->body->source_span.end_byte;
        if (!binding->entry->is_parameter && (!binding->dominated || !init ||
                (!header && !iteration_local && init->source_span.end_byte > plan->node->source_span.start_byte)))
            { plan->allowed = false; return; }
        // body-scoped lexical locals are initialized again when this iteration replays.
        if (!iteration_local) {
            int i = 0; while (i < plan->writes && plan->written[i] != binding) i++;
            if (i == plan->writes) {
                if (i == 32) { plan->allowed = false; return; }
                plan->written[plan->writes++] = binding;
            }
        }
    }
    js_ast_visit_children(node, dense_array_loop_node, opaque);
}
static MIR_label_t dense_array_loop(LmdCompiler* c, AstLoopControlNode* node, const char* name, int length) {
    if (c->dense_array_count || c->inlining || !c->function->id || node->form == LOOP_FORM_DO_WHILE ||
            c->function->eval_environment ||
            c->program->excludes_sparse_arrays || !c->program->array_holes) return NULL;
    // reflection elsewhere cannot change uncaptured locals; the visitor rejects observable loop operations.
    // a bailout in the update would replay the preceding body; admit only local numeric updates.
    if (node->update) {
        AstNode* update = node->update;
        bool increment = update->node_type == AST_NODE_UNARY &&
            (((AstUnaryNode*)update)->op == OPERATOR_JS_INCREMENT || ((AstUnaryNode*)update)->op == OPERATOR_JS_DECREMENT) &&
            ((AstUnaryNode*)update)->operand->node_type == AST_NODE_IDENT;
        bool step = update->node_type == AST_NODE_ASSIGN &&
            ((AstAssignNode*)update)->left->node_type == AST_NODE_IDENT &&
            ((AstAssignNode*)update)->right->node_type == AST_NODE_LITERAL &&
            ((AstLiteralNode*)((AstAssignNode*)update)->right)->literal_type == AST_LITERAL_NUMBER;
        if (!increment && !step) return NULL;
    }
    LmdDenseArrayLoopPlan plan = {}; plan.compiler = c; plan.node = node; plan.allowed = true;
    dense_array_loop_node((AstNode*)node, &plan);
    // a write version has no later element access or nested iteration that could replay its store.
    if (!plan.allowed || !plan.count || (plan.element_writes ?
            plan.element_writes != 1 || plan.reads != 1 || plan.nested : plan.reads < 2)) return NULL;
    AstIndex* tree = &c->program->frontend->ast_index;
    for (int i = 0; i < plan.count; i++) {
        LmdBinding* binding = plan.arrays[i];
        // receiver guards still require bindings initialized before the loop, excluding body-local arrays.
        if (!binding->entry->is_parameter && (!binding->dominated || !binding->initializer ||
                ast_index_find(tree, binding->initializer) >= ast_index_find(tree, (AstNode*)node))) return NULL;
    }
    log_debug("js mvp dense loop: %s at byte %u, %d arrays", c->function->name, node->source_span.start_byte, plan.count);
    MIR_label_t slow = label(c), done = label(c);
    plan.bail = label(c);
    for (int i = 0; i < plan.count; i++) {
        LmdValue owner = read_binding(c, plan.arrays[i], (AstNode*)node);
        if (semantic(owner) != K_ARRAY)
            branch(c, MIR_BNE, slow, reg(c, tag(c, box(c, owner))), integer(c, LMD_TYPE_ARRAY));
        if (plan.element_writes) {
            MIR_reg_t storage = em_call_1(&c->em, "mvp_lmd_array_indices_use_own_storage", MIR_T_I64,
                MIR_T_I64, reg(c, owner.reg), true);
            branch(c, MIR_BEQ, slow, reg(c, storage), integer(c, 0));
        } else branch_sparse_array(c, slow, owner.reg);
        c->dense_arrays[i] = plan.arrays[i];
    }
    for (int i = 0; i < plan.writes; i++) {
        plan.snapshots[i] = read_binding(c, plan.written[i], (AstNode*)node);
        plan.snapshots[i].reg = em_new_reg(&c->em, "dense_iteration_snapshot", plan.written[i]->integer ? MIR_T_I64 : MIR_T_D);
    }
    // holes and bounds misses replay only the current iteration, before any observable operation.
    c->dense_array_count = plan.count; c->dense_loop = &plan;
    loop(c, node, name, length, true);
    c->dense_array_count = 0; c->dense_loop = NULL;
    jump(c, done); put_label(c, plan.bail);
    for (int i = 0; i < plan.writes; i++)
        write_binding(c, plan.written[i], plan.snapshots[i], (AstNode*)node);
    put_label(c, slow);
    return done;
}
static void loop(LmdCompiler* c, AstLoopControlNode* n, const char* name, int length, bool initialized) {
    control_completion(c);
    if (!initialized) {
        scope_initialize(c, n->vars);
        if (n->init) {
            if (n->init->node_type == AST_NODE_VAR_STAM) statement(c, n->init);
            else (void)expression(c, n->init);
        }
        clone_loop_bindings(c, n->vars);
    }
    // both storage versions share initialization; a mid-loop bailout must retain its current induction value.
    MIR_label_t dense_done = initialized ? NULL : dense_array_loop(c, n, name, length);
    MIR_label_t start = label(c), test = label(c), next = label(c), done = label(c);
    LmdControl control = {c->control, done, next, name, length, (AstNode*)n}; c->control = &control;
    for (LmdControl* outer = control.parent; outer; outer = outer->parent) {
        if (outer->loop_target == (AstNode*)n) { outer->next = next; outer->stop = done; }
    }
    integer_loop(c, n, done);
    LmdLoopInterrupt interrupt(c);
    if (n->form != LOOP_FORM_DO_WHILE) jump(c, test);
    put_label(c, start);
    interrupt.poll();
    LmdNumberFacts facts = {}; facts.parent = c->number_facts;
    // eval only invalidates these facts when it can observe this function's bindings.
    if (!c->inlining && !c->function->eval_environment && n->form != LOOP_FORM_DO_WHILE &&
            n->cond && n->cond->node_type == AST_NODE_BINARY) {
        AstBinaryNode* condition = (AstBinaryNode*)n->cond;
        bool ordered = condition->op == OPERATOR_LT || condition->op == OPERATOR_LE ||
            condition->op == OPERATOR_GT || condition->op == OPERATOR_GE;
        AstNode* operands[] = {condition->left, condition->right};
        bool passive = ordered;
        for (int i = 0; passive && i < 2; i++) {
            AstNode* operand = operands[i];
            if (operand->node_type == AST_NODE_LITERAL && ((AstLiteralNode*)operand)->literal_type == AST_LITERAL_NUMBER) continue;
            LmdBinding* binding = operand->node_type == AST_NODE_IDENT ? identifier_binding(c->program, (AstIdentNode*)operand) : NULL;
            if (!binding || !binding->native || binding->captured || binding->external || binding->with_lookup ||
                    binding->owner != c->function || (binding->kinds & ~(K_NUMBER | K_UNDEFINED))) passive = false;
            else if (binding->number_present) facts.bindings[i] = binding;
        }
        // true ordered comparisons exclude both undefined and NaN; passive operands cannot overwrite each other.
        if (passive) {
            for (int i = 0; i < 2; i++) if (facts.bindings[i])
                facts.ranges[i] = ordered_integer_range(c->program, facts.bindings[i], condition);
            c->number_facts = &facts;
        }
    }
    statement(c, n->body);
    c->number_facts = facts.parent;
    put_label(c, next); clone_loop_bindings(c, n->vars);
    if (n->update) (void)expression(c, n->update);
    put_label(c, test);
    if (c->dense_loop && c->dense_loop->node == n)
        for (int i = 0; i < c->dense_loop->writes; i++) {
            LmdBinding* binding = c->dense_loop->written[i];
            move(c, c->dense_loop->snapshots[i].reg, reg(c, binding->reg), !binding->integer);
        }
    if (n->cond) branch_condition(c, n->cond, start);
    else jump(c, start);
    put_label(c, done); c->control = control.parent;
    if (dense_done) put_label(c, dense_done);
}
static LmdValue iterable_source(LmdCompiler* c, AstNode* iterable, int& projection, MIR_reg_t& selected_projection, bool* object) {
    LmdValue owner;
    projection = 6;
    selected_projection = 0;
    bool object_projection = false;
    if (iterable->node_type == AST_NODE_CALL_EXPR && ((AstCallNode*)iterable)->callee->node_type == AST_NODE_MEMBER_EXPR) {
        AstNode* receiver = ((AstFieldNode*)((AstCallNode*)iterable)->callee)->object;
        LmdBinding* binding = receiver->node_type == AST_NODE_IDENT
            ? identifier_binding(c->program, (AstIdentNode*)receiver) : NULL;
        object_projection = binding && binding->intrinsic == 5;
    }
    AstFieldNode* projection_field = iterable->node_type == AST_NODE_CALL_EXPR &&
        (((AstCallNode*)iterable)->callee->node_type == AST_NODE_MEMBER_EXPR ||
         ((AstCallNode*)iterable)->callee->node_type == AST_NODE_INDEX_EXPR)
        ? (AstFieldNode*)((AstCallNode*)iterable)->callee : NULL;
    String* projection_name = projection_field ? member_spelling(projection_field) : NULL;
    bool projection_call = projection_name && (named(projection_name, "entries") ||
        named(projection_name, "keys") || named(projection_name, "values"));
    if (!object_projection && projection_call && iterable->node_type == AST_NODE_CALL_EXPR &&
            (((AstCallNode*)iterable)->callee->node_type == AST_NODE_MEMBER_EXPR ||
             ((AstCallNode*)iterable)->callee->node_type == AST_NODE_INDEX_EXPR)) {
        AstCallNode* call = (AstCallNode*)iterable;
        LmdReference ref = reference(c, call->callee, true);
        LmdValue method = box(c, read_reference(c, ref, iterable, true));
        LmdValue* args = call_arguments(c, call, true);
        projection = named(projection_name, "entries") ? 6 : named(projection_name, "keys") ? 7 : 8;
        MIR_reg_t selected = em_new_reg(&c->em, "iterable_owner", MIR_T_I64);
        selected_projection = constant(c, 6);
        MIR_label_t builtin = label(c), selected_done = label(c);
        branch(c, MIR_BEQ, builtin, reg(c, method.reg), integer(c, mvp_lmd_method_token(projection)));
        LmdCallCapture capture = {method, args};
        move(c, selected, reg(c, box(c, ::call(c, call, &capture)).reg)); jump(c, selected_done);
        put_label(c, builtin); move(c, selected, reg(c, ref.owner.reg));
        move(c, selected_projection, integer(c, projection));
        put_label(c, selected_done); owner = boxed(c, selected);
    } else owner = box(c, expression(c, iterable));
    if (object) *object = object_projection;
    return owner;
}
// direct collection traversal mirrors Lambda loops: owner + stable position, no iterator object.
static void for_of(LmdCompiler* c, JsForOfNode* loop, const char* name = NULL, int length = 0) {
    control_completion(c); scope_initialize(c, loop->vars);
    if (loop->init) {
        LmdValue initial = expression(c, loop->init);
        if (loop->node_type == AST_NODE_FOR_IN_STAM && loop->declares_binding)
            bind_pattern(c, loop->left, initial, false);
    }
    AstNode* iterable = loop->right;
    int projection = 6; MIR_reg_t selected_projection = 0; bool object_projection = false;
    bool enumerate = loop->node_type == AST_NODE_FOR_IN_STAM;
    LmdValue enumerated, owner;
    if (enumerate) {
        enumerated = box(c, expression(c, iterable));
        unsigned primitives = K_BOOL | K_NUMBER | K_STRING | K_BIGINT | K_SYMBOL;
        unsigned kinds = semantic(enumerated) ? semantic(enumerated) : K_ANY;
        if (c->program->property_callbacks && (kinds & primitives)) {
            // key collection and deletion checks must retain the same ToObject receiver.
            MIR_reg_t object = em_new_reg(&c->em, "enumerated_object", MIR_T_I64);
            move(c, object, reg(c, enumerated.reg));
            MIR_label_t ready = label(c);
            if (kinds & K_NULL)
                branch(c, MIR_BEQ, ready, reg(c, enumerated.reg), integer(c, ITEM_NULL));
            if (kinds & K_UNDEFINED)
                branch(c, MIR_BEQ, ready, reg(c, enumerated.reg), integer(c, ITEM_JS_UNDEFINED));
            MIR_reg_t converted = em_call_2(&c->em, "mvp_lmd_box_primitive", MIR_T_I64,
                MIR_T_I64, reg(c, enumerated.reg), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), true);
            check_error(c, converted); move(c, object, reg(c, converted));
            put_label(c, ready);
            enumerated = boxed(c, object, (kinds & ~primitives) | K_OBJECT);
        }
        MIR_reg_t keys = em_call_1(&c->em, "mvp_lmd_for_in_keys", MIR_T_I64, MIR_T_I64, reg(c, enumerated.reg), true);
        check_error(c, keys); owner = boxed(c, keys, K_ARRAY); object_projection = true;
    } else if (c->program->iterators) owner = box(c, expression(c, iterable));
    else owner = iterable_source(c, iterable, projection, selected_projection, &object_projection);
    bool direct_pair = !loop->is_await && js_ast_simple_array_pattern(loop->left, 2) && projection == 6 &&
        !enumerate && pattern_iterators_are_intrinsic(c->program);
    bool intrinsic_source = !loop->is_await && pattern_iterators_are_intrinsic(c->program) &&
        (semantic(owner) == K_ARRAY || semantic(owner) == K_MAP);
    bool protocol = c->program->iterators && !enumerate && !intrinsic_source;
    bool native_map = !protocol && semantic(owner) == K_MAP;
    bool native_array = !protocol && semantic(owner) == K_ARRAY;
    bool guarded_pair = protocol && !direct_pair && !c->function->eval_environment &&
        js_ast_lexical_pair(loop);
    bool borrow_pair = (direct_pair || guarded_pair) && loop->declares_binding && !c->inlining;
    if (borrow_pair) for (AstNode* e = ((AstArrayNode*)loop->left)->item; e; e = e->next) {
        LmdBinding* b = e->node_type == AST_NODE_IDENT ? identifier_binding(c->program, (AstIdentNode*)e) : NULL;
        // both local bindings adopt their scalars before any body call or captured-cell allocation.
        if (!b || b->owner != c->function || !b->owner->id || b->captured || b->external ||
                b->reflected_global || b->native || b->intrinsic) borrow_pair = false;
    }
    guarded_pair = guarded_pair && borrow_pair;
    bool bind_components = direct_pair || guarded_pair;
    MIR_reg_t components[2] = {0, 0};
    MIR_label_t bind_pair = bind_components ? label(c) : NULL;
    if (bind_components) for (int i = 0; i < 2; i++)
        components[i] = em_new_reg(&c->em, "pair_component", MIR_T_I64);
    MIR_reg_t cursor = constant(c, 0), item = em_new_reg(&c->em, "iteration_value", MIR_T_I64);
    MIR_label_t test = label(c), array = label(c), map = label(c), body = label(c), next = label(c), done = label(c);
    MIR_reg_t active = constant(c, 0);
    MIR_reg_t general_pair = bind_components && !native_map ? constant(c, 0) : 0;
    MIR_reg_t record = protocol ? constant(c, ITEM_NULL) : 0;
    if (record) boxed(c, record);
    // iteration snapshots the owner; mutations cannot change its array/ordered-map representation.
    MIR_reg_t iterable_type = tag(c, owner);
    MIR_label_t registered = label(c), invalid = label(c), ordered = label(c);
    // without Symbol exposure this closed unit cannot replace an Array's iterator.
    if (!loop->is_await && (!protocol || !c->program->symbols))
        branch(c, MIR_BEQ, registered, reg(c, iterable_type), integer(c, LMD_TYPE_ARRAY));
    branch(c, MIR_BNE, invalid, reg(c, iterable_type), integer(c, LMD_TYPE_MAP));
    if (!protocol) branch(c, MIR_BEQ, ordered, reg(c, em_load_at(&c->em, owner.reg,
        LAMBDA_GC_OFF_CONTAINER_MAP_KIND, MIR_T_U8, "map_kind")), integer(c, MAP_KIND_ORDERED));
    put_label(c, invalid);
    if (protocol) {
        MIR_reg_t acquired = loop->is_await
            ? em_call_1(&c->em, "js_get_async_iterator", MIR_T_I64, MIR_T_I64, reg(c, owner.reg), true)
            : em_call_2(&c->em, "mvp_lmd_iterator_get", MIR_T_I64,
                MIR_T_P, reg(c, c->unit), MIR_T_I64, reg(c, owner.reg), true);
        check_error(c, acquired); move(c, record, reg(c, acquired)); move(c, active, integer(c, 1)); jump(c, registered);
    } else fail(c, LMD_MVP_CAPABILITY, iterable);
    put_label(c, ordered);
    MIR_reg_t count = em_load_at(&c->em, owner.reg, offsetof(LambdaGcOrderedMapLayout, cursors), MIR_T_I64, "active_cursors");
    em_store_at(&c->em, owner.reg, offsetof(LambdaGcOrderedMapLayout, cursors), MIR_T_I64,
        op(c, MIR_ADD, reg(c, count), integer(c, 1)));
    move(c, active, integer(c, 1)); put_label(c, registered);
    // the captured iterable's representation also fixes its stride across body mutations.
    MIR_reg_t step = constant(c, 1); MIR_label_t stride_ready = label(c);
    branch(c, MIR_BNE, stride_ready, reg(c, iterable_type), integer(c, LMD_TYPE_MAP));
    move(c, step, integer(c, 4)); put_label(c, stride_ready);
    LmdControl control = {c->control, done, next, name, length, (AstNode*)loop, owner.reg, active, record, loop->is_await}; c->control = &control;
    for (LmdControl* outer = control.parent; outer; outer = outer->parent)
        if (outer->loop_target == (AstNode*)loop) { outer->next = next; outer->stop = done; }
    LmdLoopInterrupt interrupt(c);
    put_label(c, test);
    interrupt.poll();
    if (protocol) {
        MIR_label_t native = label(c);
        branch(c, MIR_BEQ, native, reg(c, record), integer(c, ITEM_NULL));
        if (guarded_pair) {
            // The no-GC probe either leaves the cursor untouched or lends
            // both slots until the local bindings adopt them, before reentry.
            MIR_label_t fallback = label(c);
            MIR_reg_t slots = eval_scratch(c, 2 * sizeof(Item));
            MIR_reg_t second = op(c, MIR_ADD, reg(c, slots), integer(c, sizeof(Item)));
            MIR_reg_t taken = em_call_3(&c->em, "mvp_lmd_take_iterator_pair", MIR_T_I64,
                MIR_T_I64, reg(c, record), MIR_T_P, reg(c, slots), MIR_T_P, reg(c, second), true);
            branch(c, MIR_BEQ, fallback, reg(c, taken), integer(c, 0));
            for (int i = 0; i < 2; i++) {
                move(c, components[i], reg(c, em_load_at(&c->em, slots, i * sizeof(Item),
                    MIR_T_I64, "iteration_component")));
                boxed(c, components[i]);
            }
            move(c, general_pair, integer(c, 0));
            jump(c, bind_pair);
            put_label(c, fallback);
        }
        move(c, item, reg(c, iterator_value(c, record, active, done, false, loop->is_await).reg));
        jump(c, body); put_label(c, native);
    }
    if (!native_map) {
        // a proven native Map never enters array iteration or allocates its scalar snapshots.
        if (!native_array) branch(c, MIR_BNE, map, reg(c, iterable_type), integer(c, LMD_TYPE_ARRAY));
        put_label(c, array);
        branch(c, MIR_UBGE, done, reg(c, cursor), reg(c, em_load_at(&c->em, owner.reg,
            LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "iteration_length")));
        // Object projections produce a fresh dense snapshot even when the input has holes.
        LmdReference element = {NULL, owner, cursor};
        // the cursor is a numeric index already checked above, with no intervening callback.
        element.numeric_key = element.in_bounds = true;
        LmdBinding* iteration_binding = loop->left->node_type == AST_NODE_IDENT
            ? identifier_binding(c->program, (AstIdentNode*)loop->left) : NULL;
        // a local identifier adopts the scalar before the body; captured cells may allocate first.
        bool borrow_iteration = !enumerate && iteration_binding && iteration_binding->owner->id && !iteration_binding->captured &&
            !iteration_binding->external && !iteration_binding->reflected_global;
        move(c, item, reg(c, box(c, array_read(c, element, borrow_iteration || borrow_pair, false, object_projection)).reg)); jump(c, body);
    }
    // a proven native Array stays in owner/index traversal; its loop never dispatches through ordered Map storage.
    if (!native_array) {
        put_label(c, map);
        MIR_reg_t entries = em_load_at(&c->em, owner.reg, offsetof(LambdaGcOrderedMapLayout, entries), MIR_T_I64, "ordered_entries");
        branch(c, MIR_UBGE, done, reg(c, cursor), reg(c, em_load_at(&c->em, entries,
            LAMBDA_GC_OFF_LIST_LENGTH, MIR_T_I64, "ordered_length")));
        MIR_label_t live = label(c);
        MIR_reg_t marker = em_load_at(&c->em, em_array_element_address(&c->em, entries,
            op(c, MIR_ADD, reg(c, cursor), integer(c, 3)), 8), 0, MIR_T_I64, "ordered_live");
        // dense entries need no native call; the existing readonly helper skips tombstones.
        branch(c, MIR_BEQ, live, reg(c, marker), integer(c, ITEM_TRUE));
        move(c, cursor, reg(c, em_call_2(&c->em, "mvp_lmd_map_next", MIR_T_I64,
            MIR_T_I64, reg(c, owner.reg), MIR_T_I64, reg(c, cursor), true)));
        branch(c, MIR_BLT, done, reg(c, cursor), integer(c, 0));
        put_label(c, live);
        bool native_entry = direct_pair || projection == 7 || projection == 8;
        MIR_label_t ordinary_entries = selected_projection && projection != 6 ? label(c) : NULL;
        if (native_entry) {
            // an ordinary method's returned Map uses its default entry iteration.
            if (ordinary_entries) branch(c, MIR_BEQ, ordinary_entries,
                reg(c, selected_projection), integer(c, 6));
            int count = direct_pair ? 2 : 1;
            for (int i = 0; i < count; i++) {
                MIR_reg_t slot = op(c, MIR_ADD, reg(c, cursor), integer(c, direct_pair ? i : projection == 8));
                MIR_reg_t loaded = em_load_at(&c->em,
                    em_array_element_address(&c->em, entries, slot, 8), 0, MIR_T_I64, "ordered_value");
                LmdValue value = borrow_pair ? boxed(c, loaded) : stable_item(c, loaded);
                move(c, direct_pair ? components[i] : item, reg(c, value.reg));
                boxed(c, direct_pair ? components[i] : item);
            }
            if (general_pair) move(c, general_pair, integer(c, 0));
            jump(c, direct_pair ? bind_pair : body);
        }
        if (!native_entry || ordinary_entries) {
            if (ordinary_entries) put_label(c, ordinary_entries);
            MIR_reg_t entry = em_call_3(&c->em, "mvp_lmd_map_entry", MIR_T_I64,
                MIR_T_I64, reg(c, owner.reg), MIR_T_I64, reg(c, cursor), MIR_T_I64,
                selected_projection ? reg(c, selected_projection) : integer(c, projection), true);
            check_error(c, entry); move(c, item, reg(c, stable_item(c, entry).reg));
        }
    }
    put_label(c, body); LmdValue value = boxed(c, item);
    if (enumerate && semantic(enumerated) != K_STRING) {
        MIR_label_t checked = label(c);
        branch(c, MIR_BEQ, checked, reg(c, tag(c, enumerated)), integer(c, LMD_TYPE_STRING));
        MIR_reg_t present = property_access(c, LMD_PROP_HAS, enumerated.reg, value.reg);
        check_error(c, present); branch(c, MIR_BEQ, next, reg(c, present), integer(c, ITEM_FALSE));
        put_label(c, checked);
    }
    AstNode* head = loop->left;
    if (direct_pair) {
        if (!native_map) {
            move(c, general_pair, integer(c, 0));
            MIR_label_t pair = label(c);
            branch(c, MIR_BEQ, pair, reg(c, tag(c, value)), integer(c, LMD_TYPE_ARRAY));
            // native entry arrays need no iterator allocation; other values retain IteratorBindingInitialization.
            move(c, general_pair, integer(c, 1)); jump(c, bind_pair); put_label(c, pair);
        }
        // local pairs adopt both values without reentry; array_read still snapshots accessor results.
        if (!native_map) for (int i = 0; i < 2; i++) move(c, components[i], reg(c, box(c,
            array_read(c, {NULL, boxed(c, value.reg, K_ARRAY), constant(c, i), true, i}, borrow_pair)).reg));
    } else if (guarded_pair) {
        move(c, general_pair, integer(c, 1));
    }
    if (bind_components) put_label(c, bind_pair);
    // both native Map pairs and ordinary iterable values create a fresh lexical binding.
    if (loop->declares_binding) for (NameEntry* e = loop->vars ? loop->vars->first : NULL; e; e = e->next) {
        LmdBinding* b = binding(c->program, e);
        if (b && b->captured && e->is_lexical) initialize_capture(c, b, false);
    }
    if (c->function->eval_environment && loop->vars && c->eval_scope == loop->vars)
        eval_scope_enter(c, loop->vars, true);
    if (bind_components) {
        MIR_label_t general = general_pair ? label(c) : NULL, bound = general_pair ? label(c) : NULL;
        if (general_pair) branch_truth(c, general, general_pair);
        int i = 0;
        for (AstNode* e = ((AstArrayNode*)head)->item; e; e = e->next, i++) {
            LmdValue component = boxed(c, components[i]);
            write_binding(c, identifier_binding(c->program, (AstIdentNode*)e), component, e, loop->declares_binding);
        }
        if (general_pair) {
            jump(c, bound); put_label(c, general);
            bind_pattern(c, head, value, loop->declares_binding); put_label(c, bound);
        }
    } else bind_pattern(c, head, value, loop->declares_binding);
    statement(c, loop->body); put_label(c, next);
    move(c, cursor, reg(c, op(c, MIR_ADD, reg(c, cursor), reg(c, step)))); jump(c, test);
    // both normal loop exits already branch past this cold block.
    emit_iterator_error_pad(c, &control);
    put_label(c, done); release_iterators(c, control.parent); c->control = control.parent;
}
static void statement(LmdCompiler* c, AstNode* n) {
    if (!n) return;
    if (n->node_type == AST_NODE_LOOP || n->node_type == AST_NODE_FOR_IN_STAM ||
            n->node_type == AST_NODE_FOR_OF_STAM || n->node_type == JS_AST_NODE_LABELED_STATEMENT) {
        // nested backedges do not recheck the enclosing loop's numeric condition.
        for (LmdNumberFacts* facts = c->number_facts; facts; facts = facts->parent)
            for (LmdBinding*& known : facts->bindings) known = NULL;
    }
    MIR_reg_t saved_eval = c->eval_env; NameScope* saved_scope = c->eval_scope;
    switch (n->node_type) {
    case AST_SCRIPT:
        scope_initialize(c, ((AstScript*)n)->global_vars); statements(c, ((AstScript*)n)->body); break;
    case AST_NODE_IMPORT: break;
    case AST_NODE_EXPORT: {
        AstExportDeclNode* exported = (AstExportDeclNode*)n;
        if (!exported->declaration) break;
        if (!exported->is_default) { statement(c, exported->declaration); break; }
        LmdBinding* target = binding(c->program, &c->program->source_module->default_entry);
        if (!target) { statement(c, exported->declaration); break; }
        if (exported->declaration->node_type == AST_NODE_FUNC) break; // initialized with other hoisted functions
        LmdValue value = exported->declaration->node_type == AST_NODE_CLASS
            ? class_expression(c, (AstClassNode*)exported->declaration) : expression(c, exported->declaration);
        write_binding(c, target, value, n, true); break;
    }
    case AST_NODE_BLOCK:
        scope_initialize(c, ((AstBlockNode*)n)->vars); statements(c, ((AstBlockNode*)n)->statements); break;
    case JS_AST_NODE_WITH_STATEMENT: {
        JsWithStatementNode* statement_node = (JsWithStatementNode*)n;
        LmdValue input = box(c, expression(c, statement_node->object));
        MIR_reg_t object = em_call_2(&c->em, "mvp_lmd_box_primitive", MIR_T_I64,
            MIR_T_I64, reg(c, input.reg), MIR_T_I64, integer(c, ITEM_JS_UNDEFINED), true);
        check_error(c, object); boxed(c, object);
        LmdBinding* binding = c->program->with_objects[ast_index_find(&c->program->frontend->ast_index, n)];
        initialize_capture(c, binding, false);
        write_binding(c, binding, boxed(c, object), n, true);
        if (c->function->eval_environment) {
            eval_scope_enter(c, NULL, false, JS_INTERP_ENV_WITH_OBJECT);
            em_store_at(&c->em, c->eval_env, offsetof(JsInterpEnv, with_object), MIR_T_I64, object);
        }
        control_completion(c); statement(c, statement_node->body); break;
    }
    case AST_NODE_NULL: break;
    case AST_NODE_TRY_STAM: {
        AstTryNode* node = (AstTryNode*)n;
        MIR_label_t caught = label(c), thrown = label(c), normal = label(c), done = label(c);
        MIR_reg_t error = em_new_reg(&c->em, "caught_error", MIR_T_I64); boxed(c, error);
        LmdCompletion completion = {c->completion, c->control, node->finalizer,
            node->handler ? caught : thrown, error, c->eval_env, c->eval_scope};
        c->completion = &completion;
        statement(c, node->block); jump(c, normal);
        if (node->handler) {
            put_label(c, caught); completion.handler = thrown;
            JsCatchNode* handler = (JsCatchNode*)node->handler;
            scope_initialize(c, handler->vars);
            MIR_reg_t value = em_call_2(&c->em, "mvp_lmd_caught_value", MIR_T_I64,
                MIR_T_P, relocated(c, (uint64_t)c->program->library), MIR_T_I64, reg(c, error), true);
            check_error(c, value);
            if (handler->param) bind_pattern(c, handler->param, boxed(c, value), true);
            statement(c, handler->body); jump(c, normal);
        }
        c->completion = completion.parent;
        c->eval_env = saved_eval; c->eval_scope = saved_scope;
        put_label(c, thrown); statement(c, node->finalizer); return_error(c, error);
        put_label(c, normal); statement(c, node->finalizer); jump(c, done);
        put_label(c, done); break;
    }
    case AST_NODE_FUNC: {
        AstFuncNode* f = (AstFuncNode*)n;
        LmdBinding* b = binding(c->program, f->entry);
        if (b && b->entry->annex_b_outer_binding) {
            LmdBinding* outer = binding(c->program, b->entry->annex_b_outer_binding);
            write_binding(c, outer, read_binding(c, b, n), n, true);
        }
        break;
    }
    case AST_NODE_CLASS: class_expression(c, (AstClassNode*)n); break;
    case AST_NODE_RAISE_STAM: {
        AstNode* operand = ((AstRaiseNode*)n)->value;
        LmdValue value = expression(c, operand);
        MIR_reg_t error = em_call_2(&c->em, "mvp_lmd_throw", MIR_T_I64,
            MIR_T_I64, reg(c, box(c, value).reg), MIR_T_I64, integer(c, 0), true);
        return_error(c, error); break;
    }
    case AST_NODE_VAR_STAM:
        for (AstNode* d = ((AstVarDeclNode*)n)->declarations; d; d = d->next) {
            AstDeclaratorNode* declaration = (AstDeclaratorNode*)d;
            if (declaration->id->node_type != AST_NODE_IDENT) {
                bool initialize = !c->function->eval_lookup || ((AstVarDeclNode*)n)->kind != JS_VAR_VAR;
                bind_pattern(c, declaration->id, expression(c, declaration->init), initialize); continue;
            }
            LmdBinding* b = binding(c->program, ((AstIdentNode*)declaration->id)->entry);
            // an unobserved, initialized local function has only direct uses and no identity allocation.
            if (declaration->init && b->target && (AstNode*)b->target->ast == declaration->init &&
                    b->target->closed_calls && !b->observed && !b->assigned) continue;
            if (declaration->init || ((AstVarDeclNode*)n)->kind != JS_VAR_VAR) {
                LmdBinding* target = ((AstVarDeclNode*)n)->kind == JS_VAR_VAR ?
                    identifier_binding(c->program, (AstIdentNode*)declaration->id) : b;
                LmdReference resolved = {};
                if (target && target->with_lookup) resolved = with_reference(c, target, declaration->id);
                else if (((AstVarDeclNode*)n)->kind == JS_VAR_VAR && eval_reference_site(c->program, declaration->id))
                    resolved = eval_reference(c, (AstIdentNode*)declaration->id);
                // an uncaptured local adopts the scalar immediately, with no intervening call.
                bool borrow = !c->inlining && b->owner == c->function && b->owner->id &&
                    !b->captured && !b->external && !b->reflected_global && !b->native && !b->intrinsic && !resolved.with_object;
                LmdValue value = expression(c, declaration->init, borrow);
                if (!b->shape_hint || b->shape_hint->scalar_binding != b) {
                    if (resolved.with_object || resolved.eval_reference) write_reference(c, resolved, value, declaration->id);
                    else write_binding(c, b, value, d, true);
                }
            }
        }
        break;
    case AST_NODE_EXPR_STMT: {
        LmdValue evaluated = expression(c, ((AstExprStmtNode*)n)->expression);
        if (c->function->id || c->inlining) break;
        LmdValue v = box(c, evaluated);
        // retain the latest expression completion; declarations do not reset it.
        move(c, c->em.frame.return_reg, reg(c, v.reg)); break;
    }
    case AST_NODE_RETURN_STAM:
        if (c->inlining) {
            LmdInlineFrame* frame = c->inlining;
            while (frame && !frame->exit) frame = frame->parent;
            if (frame) {
                LmdValue result = expression(c, ((AstReturnNode*)n)->value);
                move(c, frame->result, reg(c, frame->result_kind != K_ANY
                    ? scalar_reg(c, result, frame->result_kind) : box(c, result).reg),
                    frame->result_kind == K_NUMBER);
                jump(c, frame->exit); break;
            }
        }
        if (c->function->ast && c->function->ast->is_async && c->function->ast->is_generator && ((AstReturnNode*)n)->value) {
            LmdValue value = box(c, expression(c, ((AstReturnNode*)n)->value));
            MIR_reg_t resumed = emit_await(c, value.reg);
            check_error(c, resumed); return_value(c, stable_item(c, resumed));
        } else {
            // JC24: self recursion is a call and must reach the stack guard.
            return_value(c, expression(c, ((AstReturnNode*)n)->value));
        }
        break;
    case AST_NODE_IF_EXPR: {
        control_completion(c);
        JsIfNode* f = (JsIfNode*)n;
        MIR_label_t alternate = label(c), done = label(c);
        branch_condition(c, f->test, alternate, false);
        LmdNumberFacts* facts = c->number_facts;
        LmdBinding* before[2] = {}, *after_then[2] = {};
        if (facts) for (int i = 0; i < 2; i++) before[i] = facts->bindings[i];
        scope_initialize(c, f->consequent_vars); statement(c, f->then); jump(c, done);
        put_label(c, alternate); c->eval_env = saved_eval; c->eval_scope = saved_scope;
        // alternatives start with the same facts; only facts valid on both exits survive the join.
        if (facts) for (int i = 0; i < 2; i++) {
            after_then[i] = facts->bindings[i]; facts->bindings[i] = before[i];
        }
        scope_initialize(c, f->alternate_vars); statement(c, f->otherwise);
        if (facts) for (int i = 0; i < 2; i++)
            if (facts->bindings[i] != after_then[i]) facts->bindings[i] = NULL;
        put_label(c, done); break;
    }
    case AST_NODE_LOOP: loop(c, (AstLoopControlNode*)n); break;
    case AST_NODE_FOR_IN_STAM: case AST_NODE_FOR_OF_STAM: for_of(c, (JsForOfNode*)n); break;
    case AST_NODE_MATCH_EXPR: {
        control_completion(c);
        JsSwitchNode* s = (JsSwitchNode*)n;
        LmdValue discriminant = box(c, expression(c, s->discriminant));
        scope_initialize(c, s->vars);
        int count = ast_linked_node_count(s->cases);
        MIR_label_t* cases = (MIR_label_t*)mem_calloc(count, sizeof(MIR_label_t), MEM_CAT_TEMP);
        MIR_label_t done = label(c), fallback = done;
        LmdControl control = {c->control, done, NULL, NULL, 0, NULL}; c->control = &control;
        int i = 0;
        for (AstNode* a = s->cases; a; a = a->next, i++) {
            cases[i] = label(c); AstMatchArm* arm = (AstMatchArm*)a;
            if (!arm->test) fallback = cases[i];
            else branch_truth(c, cases[i], equal(c, discriminant, expression(c, arm->test), false).reg);
        }
        jump(c, fallback); i = 0;
        for (AstNode* a = s->cases; a; a = a->next, i++) {
            put_label(c, cases[i]); statements(c, ((AstMatchArm*)a)->body);
        }
        put_label(c, done); c->control = control.parent; mem_free(cases); break;
    }
    case AST_NODE_BREAK_STAM: case AST_NODE_CONTINUE_STAM: {
        AstBreakContinueNode* b = (AstBreakContinueNode*)n;
        bool next = n->node_type == AST_NODE_CONTINUE_STAM;
        LmdControl* control = c->control;
        for (; control; control = control->parent) {
            if (b->label) {
                if (!control->label || control->label_len != b->label_len ||
                    memcmp(control->label, b->label, b->label_len)) continue;
            } else if (control->label && !control->next) continue;
            if (next && !control->next) continue;
            completion_cleanup(c, control);
            release_iterators(c, control);
            jump(c, next ? control->next : control->stop); break;
        }
        if (!control) mvp_lmd_program_diagnostic(c->program, n, "invalid control target"); break;
    }
    default:
        if (n->node_type == JS_AST_NODE_LABELED_STATEMENT) {
            JsLabeledStatementNode* l = (JsLabeledStatementNode*)n;
            // the parser represents an empty statement with a null body.
            if (!l->body) break;
            if (l->body->node_type == AST_NODE_LOOP) loop(c, (AstLoopControlNode*)l->body, l->label, l->label_len);
            else if (l->body->node_type == AST_NODE_FOR_OF_STAM || l->body->node_type == AST_NODE_FOR_IN_STAM) for_of(c, (JsForOfNode*)l->body, l->label, l->label_len);
            else {
                MIR_label_t done = label(c);
                AstNode* target = l->body;
                while (target && target->node_type == JS_AST_NODE_LABELED_STATEMENT)
                    target = ((JsLabeledStatementNode*)target)->body;
                LmdControl control = {c->control, done, NULL, l->label, l->label_len,
                    target && target->node_type == AST_NODE_LOOP ? target : NULL}; c->control = &control;
                statement(c, l->body); put_label(c, done); c->control = control.parent;
            }
        } else mvp_lmd_program_diagnostic(c->program, n, "statement outside MVP scope");
    }
    c->eval_env = saved_eval; c->eval_scope = saved_scope;
}

struct LmdImport { const char* name; void* address; JitImportMetadata audit; };
#define SCALAR JIT_VALUE_NON_GC_SCALAR
#define ITEM JIT_VALUE_BOXED_ITEM
#define GC_PTR JIT_VALUE_RAW_GC_POINTER
#define RAW_PTR JIT_VALUE_RAW_NON_GC_POINTER
#define ARG(i, cls) JIT_ARG_CLASS(i, cls)
#define AUDIT(gc, cls, args) {gc, JIT_REENTRY_NO, cls, args, \
    JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE) | JIT_IMPORT_NUMBER_STACK_PRESERVES | \
    JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}
#define REENTRY(gc, cls, args) {gc, JIT_REENTRY_YES, cls, args, \
    JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE) | JIT_IMPORT_NUMBER_STACK_PRESERVES | \
    JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}
#define COERCION_IMPORT(name, args) \
    {#name, (void*)name, REENTRY(JIT_EFFECT_MAY_GC, ITEM, args)}, \
    {#name "_fixed", (void*)name, AUDIT(JIT_EFFECT_MAY_GC, ITEM, args)}
static const LmdImport imports[] = {
    {"mvp_lmd_execution_interrupt_status", (void*)mvp_lmd_execution_interrupt_status,
        {JIT_EFFECT_MAY_GC, JIT_REENTRY_NO, ITEM, 0,
         JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE) | JIT_IMPORT_NUMBER_STACK_PRESERVES |
         JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_MAY_SET, 0}},
    // the TS-only type() call uses this shared helper in the active MIR engine.
    {"ts_type_info", (void*)ts_type_info, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM))},
    {"lambda_recovery_publish_fault_item", (void*)lambda_recovery_publish_fault_item,
        AUDIT(JIT_EFFECT_NO_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,SCALAR)|ARG(2,SCALAR))},
    {"mvp_lmd_dynamic_environment", (void*)mvp_lmd_dynamic_environment, AUDIT(JIT_EFFECT_MAY_GC, GC_PTR,
        ARG(0,RAW_PTR)|ARG(1,RAW_PTR)|ARG(2,GC_PTR)|ARG(3,SCALAR))},
    {"mvp_lmd_dynamic_initialize_body", (void*)mvp_lmd_dynamic_initialize_body, {JIT_EFFECT_MAY_GC,
        JIT_REENTRY_NO, ITEM, ARG(0,RAW_PTR)|ARG(1,GC_PTR)|ARG(2,GC_PTR),
        JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE) | JIT_IMPORT_ARGS_BORROWED_AUDITED,
        JIT_EXCEPTION_PRESERVES, 0}},
    // interpreter scalar snapshots remain in the caller's number extent until its epilogue.
    {"mvp_lmd_dynamic_eval", (void*)mvp_lmd_dynamic_eval, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM,
        ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,RAW_PTR), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE) |
        JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_dynamic_reference", (void*)mvp_lmd_dynamic_reference, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM,
        ARG(0,RAW_PTR)|ARG(1,RAW_PTR)|ARG(2,RAW_PTR)|ARG(3,ITEM)|ARG(4,ITEM)|ARG(5,SCALAR),
        JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE) | JIT_IMPORT_ARGS_BORROWED_AUDITED,
        JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_property_with_receiver", (void*)mvp_lmd_property_with_receiver, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR)|ARG(4,ITEM))},
    {"js_typed_array_get", (void*)js_typed_array_get, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM))},
    {"mvp_lmd_typed_array_store", (void*)mvp_lmd_typed_array_store, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR)|ARG(2,ITEM))},
    {"mvp_lmd_set_prototype", (void*)mvp_lmd_set_prototype, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM))},
    {"mvp_lmd_get_prototype", (void*)mvp_lmd_get_prototype, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM))},
    {"mvp_lmd_define_accessor", (void*)mvp_lmd_define_accessor, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"it2d", (void*)it2d, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM))},
    {"bigint_from_string", (void*)bigint_from_string, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,SCALAR))},
    {"bigint_is_zero", (void*)bigint_is_zero, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM))},
    {"bigint_to_double", (void*)bigint_to_double, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM))},
    {"mvp_lmd_bigint_binary", (void*)mvp_lmd_bigint_binary, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_dynamic_binary", (void*)mvp_lmd_dynamic_binary, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,SCALAR)|ARG(1,ITEM)|ARG(2,ITEM))},
    {"mvp_lmd_bigint_to_string", (void*)mvp_lmd_bigint_to_string, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR))},
    {"mvp_lmd_array_flatten", (void*)mvp_lmd_array_flatten, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR)|ARG(2,SCALAR)|ARG(3,RAW_PTR))},
    {"mvp_lmd_array_to_string", (void*)mvp_lmd_array_to_string, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    COERCION_IMPORT(mvp_lmd_primitive_to_string, ARG(0,ITEM)|ARG(1,SCALAR)),
    {"mvp_lmd_box_primitive", (void*)mvp_lmd_box_primitive, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM))},
    COERCION_IMPORT(mvp_lmd_primitive_to_number, ARG(0,ITEM)|ARG(1,SCALAR)),
    COERCION_IMPORT(mvp_lmd_to_primitive, ARG(0,ITEM)|ARG(1,SCALAR)|ARG(2,SCALAR)),
    {"mvp_lmd_fail", (void*)mvp_lmd_fail, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,SCALAR)|ARG(1,SCALAR)|ARG(2,RAW_PTR))},
    // Keep the MIR import namespace stable while binding the shared no-GC scanners.
    {"mvp_lmd_string_to_number", (void*)js_string_to_number, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,GC_PTR))},
    {"mvp_lmd_parse_number", (void*)js_parse_number_text, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,GC_PTR)|ARG(1,SCALAR))},
    {"mvp_lmd_number_to_string", (void*)mvp_lmd_number_to_string, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,SCALAR))},
    {"mvp_lmd_number_to_radix_string", (void*)mvp_lmd_number_to_radix_string, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,SCALAR)|ARG(1,SCALAR))},
    {"mvp_lmd_string_pad", (void*)mvp_lmd_string_pad, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_number_to_fixed", (void*)mvp_lmd_number_to_fixed, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,SCALAR)|ARG(1,SCALAR))},
    {"mvp_lmd_parse_integer", (void*)js_parse_integer_text, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,GC_PTR)|ARG(1,SCALAR))},
    {"mvp_lmd_string_concat", (void*)mvp_lmd_string_concat, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM))},
    {"fn_strcat3", (void*)fn_strcat3, AUDIT(JIT_EFFECT_MAY_GC, GC_PTR, ARG(0,GC_PTR)|ARG(1,GC_PTR)|ARG(2,GC_PTR))},
    {"fn_strcat4", (void*)fn_strcat4, AUDIT(JIT_EFFECT_MAY_GC, GC_PTR, ARG(0,GC_PTR)|ARG(1,GC_PTR)|ARG(2,GC_PTR)|ARG(3,GC_PTR))},
    {"fn_strcat5", (void*)fn_strcat5, AUDIT(JIT_EFFECT_MAY_GC, GC_PTR, ARG(0,GC_PTR)|ARG(1,GC_PTR)|ARG(2,GC_PTR)|ARG(3,GC_PTR)|ARG(4,GC_PTR))},
    {"fn_strcat6", (void*)fn_strcat6, AUDIT(JIT_EFFECT_MAY_GC, GC_PTR, ARG(0,GC_PTR)|ARG(1,GC_PTR)|ARG(2,GC_PTR)|ARG(3,GC_PTR)|ARG(4,GC_PTR)|ARG(5,GC_PTR))},
    {"fn_strcat_many", (void*)fn_strcat_many, AUDIT(JIT_EFFECT_MAY_GC, GC_PTR, ARG(0,SCALAR)|ARG(1,SCALAR))},
    {"fn_string_freeze", (void*)fn_string_freeze, AUDIT(JIT_EFFECT_NO_GC, GC_PTR, ARG(0,GC_PTR))},
    {"mvp_lmd_string_compare", (void*)mvp_lmd_string_compare, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM)|ARG(1,ITEM))},
    {"js_string_equal", (void*)js_string_equal, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM)|ARG(1,ITEM))},
    {"js_process_stdout_write", (void*)js_process_stdout_write, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM))},
    {"js_process_stderr_write", (void*)js_process_stderr_write, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM))},
    {"mvp_lmd_string_at", (void*)mvp_lmd_string_at, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR)|ARG(2,SCALAR))},
    {"mvp_lmd_string_range", (void*)mvp_lmd_string_range, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR)|ARG(2,SCALAR)|ARG(3,SCALAR))},
    {"mvp_lmd_string_search", (void*)mvp_lmd_string_search, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR)|ARG(3,SCALAR))},
    {"mvp_lmd_string_split", (void*)mvp_lmd_string_split, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"fn_lower", (void*)fn_lower, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM))},
    {"mvp_lmd_regexp_new", (void*)mvp_lmd_regexp_new, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,ITEM))},
    {"mvp_lmd_regexp_string_method", (void*)mvp_lmd_regexp_string_method, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM,
        ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,ITEM)|ARG(4,SCALAR),
        JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED,
        JIT_EXCEPTION_PRESERVES, 0}},
    {"fn_upper", (void*)fn_upper, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM))},
    {"mvp_lmd_number_pow", (void*)mvp_lmd_number_pow, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR)|ARG(1,SCALAR))},
    {"mvp_lmd_string_key", (void*)mvp_lmd_string_key, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,GC_PTR)|ARG(1,SCALAR))},
    {"mvp_lmd_array_store", (void*)mvp_lmd_array_store, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR)|ARG(2,ITEM))},
    {"mvp_lmd_array_indices_use_own_storage", (void*)mvp_lmd_array_indices_use_own_storage, AUDIT(JIT_EFFECT_MAY_GC, SCALAR, ARG(0,ITEM))},
    {"array_reverse_in_place", (void*)array_reverse_in_place, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,GC_PTR))},
    {"mvp_lmd_array_method_value", (void*)mvp_lmd_array_method_value, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_property_read", (void*)mvp_lmd_property_read, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_array_method_value_fixed", (void*)mvp_lmd_array_method_value, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_array_visit", (void*)mvp_lmd_array_visit, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,RAW_PTR)|ARG(2,SCALAR)|ARG(3,SCALAR))},
#define LMD_ARRAY_EDIT_IMPORT(id, token, name, arity) \
    {"mvp_lmd_array_" #token, (void*)mvp_lmd_array_##token, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,RAW_PTR)|ARG(2,SCALAR))},
    JS_ARRAY_EDITS(LMD_ARRAY_EDIT_IMPORT)
#undef LMD_ARRAY_EDIT_IMPORT
    {"mvp_lmd_array_edit", (void*)mvp_lmd_array_edit, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,RAW_PTR)|ARG(2,SCALAR)|ARG(3,SCALAR))},
    {"mvp_lmd_for_in_keys", (void*)mvp_lmd_for_in_keys, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM))},
    {"mvp_lmd_array_sort", (void*)mvp_lmd_array_sort, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM)|ARG(1,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_array_spread", (void*)mvp_lmd_array_spread, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_array_new", (void*)mvp_lmd_array_new, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,SCALAR))},
    {"mvp_lmd_array_from_recipe", (void*)mvp_lmd_array_from_recipe, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR))},
    {"mvp_lmd_array_own_item", (void*)mvp_lmd_array_own_item, AUDIT(JIT_EFFECT_NO_GC, ITEM, ARG(0,GC_PTR)|ARG(1,SCALAR))},
    {"mvp_lmd_is_callable", (void*)mvp_lmd_is_callable, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM))},
    {"mvp_lmd_array_index_property", (void*)mvp_lmd_array_index_property, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_array_resize", (void*)mvp_lmd_array_resize, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR))},
    {"fn_slice", (void*)fn_slice, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM))},
    {"heap_calloc_closure_env", (void*)heap_calloc_closure_env, AUDIT(JIT_EFFECT_MAY_GC, GC_PTR, ARG(0,SCALAR))},
    {"str_repeat", (void*)str_repeat, AUDIT(JIT_EFFECT_MAY_GC, GC_PTR, ARG(0,GC_PTR)|ARG(1,SCALAR))},
    {"fn_join2", (void*)fn_join2, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM))},
    {"mvp_lmd_class_property", (void*)mvp_lmd_class_property, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_dynamic_global", (void*)mvp_lmd_dynamic_global, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR)|ARG(4,SCALAR))},
    // the closed-unit admission proof excludes guest callbacks; storage and C ABI are shared.
    {"mvp_lmd_class_property_fixed", (void*)mvp_lmd_class_property_fixed, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_class_property_host", (void*)mvp_lmd_class_property_host, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_private_names_initialize", (void*)mvp_lmd_private_names_initialize, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,RAW_PTR)|ARG(2,SCALAR))},
    {"map_shape_field_to_item", (void*)map_shape_field_to_item, AUDIT(JIT_EFFECT_NO_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,RAW_PTR))},
    {"mvp_lmd_owns_properties", (void*)mvp_lmd_owns_properties, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM))},
    {"shape_entry_storage", (void*)shape_entry_storage, AUDIT(JIT_EFFECT_NO_GC, RAW_PTR, ARG(0,RAW_PTR))},
    {"typemap_hash_lookup_key", (void*)typemap_hash_lookup_key, AUDIT(JIT_EFFECT_NO_GC, RAW_PTR, ARG(0,RAW_PTR)|ARG(1,GC_PTR))},
    {"map_field_store", (void*)map_field_store, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"map_shape_set", (void*)map_shape_set, AUDIT(JIT_EFFECT_MAY_GC, SCALAR, ARG(0,GC_PTR)|ARG(1,GC_PTR)|ARG(2,ITEM))},
    {"map_shape_set_text", (void*)map_shape_set_text, AUDIT(JIT_EFFECT_MAY_GC, SCALAR, ARG(0,GC_PTR)|ARG(1,GC_PTR)|ARG(2,ITEM))},
    {"map_shape_delete", (void*)map_shape_delete, AUDIT(JIT_EFFECT_MAY_GC, SCALAR, ARG(0,GC_PTR)|ARG(1,GC_PTR))},
    {"map_shape_delete_text", (void*)map_shape_delete_text, AUDIT(JIT_EFFECT_MAY_GC, SCALAR, ARG(0,GC_PTR)|ARG(1,GC_PTR))},
    {"mvp_lmd_class_new", (void*)mvp_lmd_class_new, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,ITEM))},
    {"mvp_lmd_object_from_constructor", (void*)mvp_lmd_object_from_constructor,
        REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,RAW_PTR)|ARG(2,SCALAR))},
    {"mvp_lmd_class_initialize_instance", (void*)mvp_lmd_class_initialize_instance, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_private_element", (void*)mvp_lmd_private_element, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_template_object", (void*)mvp_lmd_template_object, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,RAW_PTR)|ARG(2,SCALAR))},
    {"mvp_lmd_with_binding", (void*)mvp_lmd_with_binding, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_function_set_name", (void*)mvp_lmd_function_set_name, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_class_invoke", (void*)mvp_lmd_class_invoke, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, SCALAR,
        ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,RAW_PTR)|ARG(3,SCALAR)|ARG(4,ITEM),
        JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED,
        JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_function_home", (void*)mvp_lmd_function_home, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR))},
    {"mvp_lmd_class_super", (void*)mvp_lmd_class_super, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR))},
    {"mvp_lmd_constructor_result", (void*)mvp_lmd_constructor_result, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_instanceof", (void*)mvp_lmd_instanceof, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_instanceof_dynamic", (void*)mvp_lmd_instanceof, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_throw", (void*)mvp_lmd_throw, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR))},
    {"mvp_lmd_caught_value", (void*)mvp_lmd_caught_value, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,ITEM))},
    {"js_get_async_iterator", (void*)js_get_async_iterator, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"js_async_iterator_step_result", (void*)js_async_iterator_step_result, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"js_iterator_result_done", (void*)js_iterator_result_done, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"js_gen_park", (void*)js_gen_park, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM)|ARG(1,SCALAR), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"js_gen_is_return_signal", (void*)js_gen_is_return_signal, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, SCALAR, ARG(0,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"js_gen_is_throw_signal", (void*)js_gen_is_throw_signal, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, SCALAR, ARG(0,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"js_gen_return_signal_value", (void*)js_gen_return_signal_value, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"js_gen_throw_signal_value", (void*)js_gen_throw_signal_value, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_iterator_close_mode", (void*)mvp_lmd_iterator_close_mode, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_generator_park", (void*)mvp_lmd_generator_park, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM)|ARG(1,SCALAR), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_compact_generator_park", (void*)mvp_lmd_compact_generator_park, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM)|ARG(1,SCALAR), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"js_await_park", (void*)js_await_park, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_dynamic_import_value", (void*)mvp_lmd_dynamic_import_value, AUDIT(JIT_EFFECT_MAY_GC, ITEM,
        ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_generator_resume_kind", (void*)mvp_lmd_generator_resume_kind, AUDIT(JIT_EFFECT_NO_GC, SCALAR, 0)},
    {"mvp_lmd_iterator_get", (void*)mvp_lmd_iterator_get, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,RAW_PTR)|ARG(1,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_iterator_step", (void*)mvp_lmd_iterator_step, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_iterator_step_read_value", (void*)mvp_lmd_iterator_step_read_value,
        {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM)|ARG(1,SCALAR),
            JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_DYNAMIC)|JIT_IMPORT_ARGS_BORROWED_AUDITED,
            JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_iterator_close", (void*)mvp_lmd_iterator_close, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM)|ARG(1,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_iterator_collect", (void*)mvp_lmd_iterator_collect, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,ITEM)|ARG(4,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_call_array", (void*)mvp_lmd_call_array, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,ITEM), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_F64)|JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"mvp_lmd_function_new", (void*)mvp_lmd_function_new, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,SCALAR)|ARG(1,RAW_PTR))},
    {"mvp_lmd_arguments_new", (void*)mvp_lmd_arguments_new, AUDIT(JIT_EFFECT_MAY_GC, ITEM,
        ARG(0,ITEM)|ARG(1,RAW_PTR)|ARG(2,SCALAR)|ARG(3,ITEM)|ARG(4,SCALAR))},
    COERCION_IMPORT(mvp_lmd_property_key, ARG(0,ITEM)),
    {"mvp_lmd_object_new", (void*)mvp_lmd_object_new, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,SCALAR))},
    {"mvp_lmd_property_get", (void*)mvp_lmd_property_get, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_property_get_fixed", (void*)mvp_lmd_property_get, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_property_set", (void*)mvp_lmd_property_set, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM))},
    {"mvp_lmd_property_set_fixed", (void*)mvp_lmd_property_set, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM))},
    {"mvp_lmd_property_delete", (void*)mvp_lmd_property_delete, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM))},
    {"mvp_lmd_property_has", (void*)mvp_lmd_property_has, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"mvp_lmd_object_project", (void*)mvp_lmd_object_project, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR))},
    {"mvp_lmd_object_project_fixed", (void*)mvp_lmd_object_project, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR))},
    {"mvp_lmd_object_copy", (void*)mvp_lmd_object_copy, REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR)|ARG(3,ITEM))},
    {"mvp_lmd_named_set", (void*)static_cast<Item (*)(Item, const char*, Item, int)>(mvp_lmd_named_set), AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,RAW_PTR)|ARG(2,ITEM)|ARG(3,SCALAR))},
    {"mvp_lmd_map_call", (void*)mvp_lmd_map_call, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,ITEM)|ARG(3,ITEM))},
    {"mvp_lmd_same_value_zero", (void*)mvp_lmd_same_value_zero, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM)|ARG(1,ITEM))},
    {"mvp_lmd_take_iterator_pair", (void*)mvp_lmd_take_iterator_pair,
        AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM)|ARG(1,RAW_PTR)|ARG(2,RAW_PTR))},
    {"mvp_lmd_map_next", (void*)mvp_lmd_map_next, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,ITEM)|ARG(1,SCALAR))},
    {"mvp_lmd_map_entry", (void*)mvp_lmd_map_entry, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,SCALAR)|ARG(2,SCALAR))},
    {"array", (void*)array, AUDIT(JIT_EFFECT_MAY_GC, GC_PTR, 0)},
    {"array_num_new", (void*)array_num_new, AUDIT(JIT_EFFECT_MAY_GC, GC_PTR, ARG(0,SCALAR)|ARG(1,SCALAR))},
    {"array_reserve_append_slots", (void*)array_reserve_append_slots, AUDIT(JIT_EFFECT_MAY_GC, SCALAR, ARG(0,GC_PTR)|ARG(1,SCALAR))},
    {"array_copy_owned_items", (void*)array_copy_owned_items, AUDIT(JIT_EFFECT_NO_GC, SCALAR,
        ARG(0,GC_PTR)|ARG(1,SCALAR)|ARG(2,RAW_PTR)|ARG(3,SCALAR))},
    {"js_module_binding_get", (void*)js_module_binding_get, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR))},
    {"js_interp_capture_read", (void*)js_interp_capture_read,
        AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,RAW_PTR)|ARG(2,RAW_PTR))},
    {"js_interp_publish_export_bindings", (void*)js_interp_publish_export_bindings,
        AUDIT(JIT_EFFECT_MAY_GC, SCALAR, ARG(0,RAW_PTR)|ARG(1,RAW_PTR)|ARG(2,ITEM))},
    {"js_set_global_property_after_with_lookup", (void*)js_set_global_property_after_with_lookup,
        REENTRY(JIT_EFFECT_MAY_GC, ITEM, ARG(0,ITEM)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"js_module_import_meta", (void*)js_module_import_meta, AUDIT(JIT_EFFECT_MAY_GC, ITEM, ARG(0,RAW_PTR))},
    {"mvp_lmd_dynamic_import", (void*)mvp_lmd_dynamic_import, {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, ITEM,
        ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,RAW_PTR), JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_NONE)|JIT_IMPORT_NUMBER_STACK_PRESERVES|
        JIT_IMPORT_ARGS_BORROWED_AUDITED, JIT_EXCEPTION_PRESERVES, 0}},
    {"lambda_module_var_at", (void*)lambda_module_var_at, AUDIT(JIT_EFFECT_NO_GC, ITEM, ARG(0,RAW_PTR)|ARG(1,SCALAR))},
    {"lambda_module_var_store", (void*)lambda_module_var_store, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,RAW_PTR)|ARG(1,SCALAR)|ARG(2,ITEM))},
    {"owned_item_slot_store", (void*)owned_item_slot_store, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,RAW_PTR)|ARG(1,SCALAR)|ARG(2,SCALAR)|ARG(3,ITEM))},
    {"lambda_item_adopt_scalar_home", (void*)lambda_item_adopt_scalar_home, AUDIT(JIT_EFFECT_NO_GC, ITEM, ARG(0,ITEM)|ARG(1,RAW_PTR))},
    {"js_string_utf16_length", (void*)js_string_utf16_length, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,GC_PTR))},
    {"fmod", (void*)(double (*)(double, double))fmod, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR)|ARG(1,SCALAR))},
    {"sqrt", (void*)(double (*)(double))sqrt, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR))},
    {"sin", (void*)(double (*)(double))sin, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR))},
    {"cos", (void*)(double (*)(double))cos, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR))},
    {"math_splitmix64", (void*)math_splitmix64, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,RAW_PTR))},
    {"floor", (void*)(double (*)(double))floor, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR))},
    {"ceil", (void*)(double (*)(double))ceil, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR))},
    {"trunc", (void*)(double (*)(double))trunc, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR))},
    {"copysign", (void*)(double (*)(double, double))copysign, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR)|ARG(1,SCALAR))},
    {"fn_abs_f", (void*)fn_abs_f, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR))},
    {"fn_min2_u", (void*)fn_min2_u, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR)|ARG(1,SCALAR))},
    {"guard_math_call", (void*)guard_math_call, AUDIT(JIT_EFFECT_MAY_GC, SCALAR, ARG(0,RAW_PTR)|ARG(1,ITEM)|ARG(2,SCALAR))},
    {"fn_max2_u", (void*)fn_max2_u, AUDIT(JIT_EFFECT_NO_GC, SCALAR, ARG(0,SCALAR)|ARG(1,SCALAR))},

};
#undef COERCION_IMPORT
static bool import_metadata(const char* name, JitImportMetadata* out) {
    for (const LmdImport& entry : imports) if (!strcmp(name, entry.name)) { *out = entry.audit; return true; }
    if (!strcmp(name, "lambda_side_stack_ensure_for") || !strcmp(name, "lambda_stack_is_exhausted"))
        return jit_import_get_metadata(name, out);
    log_error("mvp-lmd-import: rejected import %s", name); abort();
}
static void* import_resolver(const char* name) {
    for (const LmdImport& entry : imports) if (!strcmp(name, entry.name)) return entry.address;
    for (int i = 0; i < jit_runtime_import_count; i++)
        if (!strcmp(name, jit_runtime_imports[i].name) &&
            (!strcmp(name, "lambda_side_stack_ensure_for") || !strcmp(name, "lambda_stack_is_exhausted")))
            return (void*)jit_runtime_imports[i].func;
    log_error("mvp-lmd-link: rejected import %s", name); return NULL;
}

static const MIR_var_t entry_arguments[] = {{MIR_T_P, "runtime", 0}, {MIR_T_P, "unit", 0},
    {MIR_T_P, "arguments", 0}, {MIR_T_I64, "argc", 0}, {MIR_T_I64, "self", 0},
    {MIR_T_I64, "receiver", 0}, {MIR_T_I64, "new_target", 0}};
static void emit_return(LmdCompiler* c, bool unentered = false) {
    MirFrameState* frame = &c->em.frame;
    MIR_reg_t result, companion;
    if (unentered) {
        // the reserved fault carrier requires no allocation or entered root frame.
        MIR_reg_t error = em_call_3(&c->em, "lambda_recovery_publish_fault_item", MIR_T_I64,
            MIR_T_P, reg(c, frame->runtime), MIR_T_I64, integer(c, LAMBDA_FAULT_STACK_OVERFLOW),
            MIR_T_I64, integer(c, ERR_OK), false);
        result = c->function->native ? (frame->return_type == MIR_T_D
            ? to_number(c, number(c, 0)) : constant(c, 0)) : error;
        companion = c->function->native ? error : constant(c, 0);
    } else if (c->function->native) {
        result = frame->return_reg; companion = frame->error_return_reg;
    } else if (fn_return_shape_may_be_pending(frame->plan.return_shape))
        em_build_pending_pair(&c->em, frame->return_reg, &result, &companion);
    else { result = frame->return_reg; companion = constant(c, 0); }
    bool pair = em_returns_result_pair(frame->plan.companion);
    if (em_returns_companion_slot(frame->plan.companion))
        em_store_frame_top(&c->em, frame->runtime, offsetof(Context, mir_companion_slot), companion);
    if (!unentered) {
        if (c->caller_file)
            em_store_at(&c->em, frame->runtime, c->caller_file_offset, MIR_T_I64, c->caller_file);
        em_store_frame_top(&c->em, frame->runtime, offsetof(Context, side_root_top), frame->root_base);
        // audited MVP imports preserve the watermark; only owned scalar storage needs an extent.
        if (frame->scalar_home_count || frame->fixed_number_slots || frame->number_frame_required)
            em_store_frame_top(&c->em, frame->runtime, offsetof(Context, side_number_top), frame->number_base);
    }
    em_emit_insn(&c->em, pair ? MIR_new_ret_insn(c->em.ctx, 2, reg(c, result), reg(c, companion))
        : MIR_new_ret_insn(c->em.ctx, 1, reg(c, result)));
}
static bool compile_function(MvpLmdProgram* p, LmdFunction* f, uint32_t* instruction_count) {
    LmdCompiler c = {}; c.program = p; c.function = f;
    f->compact_kind = mvp_lmd_generator_compact_kind(f->ast);
    c.compact_generator_kind = f->compact_kind;
    c.em.ctx = p->mir; c.em.call_owner = &c; c.em.root_call_value = root_value;
    c.em.lookup_import_metadata = import_metadata; c.em.import_cache = p->import_cache;
    c.em.helper_results_skip_rehome = true;
    c.em.name_pool = p->frontend->name_pool;
    MIR_type_t result_types[] = {f->native && f->returns == K_NUMBER && !f->integer ? MIR_T_D : MIR_T_I64, MIR_T_I64};
    // the MIR API interns descriptor names; keep the reusable template immutable.
    MIR_var_t arguments[LAMBDA_MAX_FUNCTION_ARGS]; memcpy(arguments, f->signature, f->arity * sizeof(MIR_var_t));
    f->item = MIR_new_func_arr(p->mir, f->name, em_return_nres(f->return_abi.companion), result_types, f->arity, arguments);
    c.em.func_item = f->item; c.em.func = MIR_get_item_func(p->mir, f->item);
    MirFrameState* frame = &c.em.frame;
    frame->active = true; frame->number_active = true; frame->item_return = !f->native;
    frame->return_type = result_types[0]; frame->scalar_return_mode = f->return_abi.normal.scalar_class;
    frame->return_lane_kind = f->native ? RETURN_LANE_ERROR : RETURN_LANE_SCALAR;
    frame->runtime = MIR_reg(p->mir, "runtime", c.em.func);
    c.unit = MIR_reg(p->mir, "unit", c.em.func);
    if (!f->direct_args) {
        c.arguments = MIR_reg(p->mir, "arguments", c.em.func);
        c.argc = MIR_reg(p->mir, "argc", c.em.func);
        c.self = MIR_reg(p->mir, "self", c.em.func);
        if (p->receiver_abi) {
            c.receiver = MIR_reg(p->mir, "receiver", c.em.func);
            c.new_target = MIR_reg(p->mir, "new_target", c.em.func);
            root_value(&c, c.receiver, JIT_VALUE_BOXED_ITEM);
            root_value(&c, c.new_target, JIT_VALUE_BOXED_ITEM);
        }
    }
    for (int i = 0; i < f->arity; i++)
        em_function_argument_register(&c.em, MIR_reg(p->mir, f->signature[i].name, c.em.func));
    frame->root_base = em_new_reg(&c.em, "root_frame", MIR_T_I64);
    frame->root_end = em_new_reg(&c.em, "root_end", MIR_T_I64);
    frame->number_base = em_new_reg(&c.em, "number_frame", MIR_T_I64);
    frame->return_reg = em_new_reg(&c.em, "completion", frame->return_type);
    if (f->native) frame->error_return_reg = em_new_reg(&c.em, "error", MIR_T_I64);
    else root_value(&c, frame->return_reg, JIT_VALUE_BOXED_ITEM);
    frame->anchor = label(&c); frame->return_label = label(&c);
    frame->native_stack_overflow = label(&c);
    frame->plan.entry_kind = f->native ? FN_ENTRY_NATIVE_BODY : FN_ENTRY_BOXED_BODY;
    frame->plan.entry_mode = f->native ? MIR_ENTRY_BOUND_INTERNAL : MIR_ENTRY_CHECKED;
    frame->plan.debug_name = f->name;
    em_plan_bind_return(&frame->plan, &f->return_abi, !f->native);
    put_label(&c, frame->anchor);
    if (p->dynamic_source && p->frontend->reference) {
        // measure the inherited layout from the Context pointer passed to generated code.
        EvalContext marker;
        c.caller_file_offset = (size_t)((char*)&marker.current_file - (char*)(Context*)&marker);
        // escaped module callbacks create dynamic code in their defining source.
        c.caller_file = em_load_at(&c.em, frame->runtime, c.caller_file_offset, MIR_T_I64, "caller_file");
        em_store_at(&c.em, frame->runtime, c.caller_file_offset, MIR_T_I64,
            relocated_constant(&c, (uint64_t)p->frontend->reference));
    }
    if (!f->native) move(&c, frame->return_reg, integer(&c, ITEM_JS_UNDEFINED));
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        b->scalar_home = 0;
        if (b->owner == f && b->captured) {
            // a captured binding's existing register owns the cell, without a second unused value register.
            b->reg = em_new_reg(&c.em, "binding_cell", MIR_T_I64);
            root_value(&c, b->reg, JIT_VALUE_BOXED_ITEM);
            continue;
        }
        if (b->owner != f || (!f->id && !b->native)) continue;
        b->reg = em_new_reg(&c.em, "binding", b->native && (b->kinds & K_NUMBER) && !b->integer ? MIR_T_D : MIR_T_I64);
        b->number_present = b->native && b->kinds == (K_NUMBER | K_UNDEFINED)
            ? em_new_reg(&c.em, "binding_present", MIR_T_I64) : 0;
        if (!b->native) root_value(&c, b->reg, JIT_VALUE_BOXED_ITEM);
    }
    if (f->eval_capture) {
        MIR_reg_t capture = em_load_at(&c.em, c.self, offsetof(Function, closure_env), MIR_T_I64, "eval_capture");
        int slot = function_capture_count(f, f->object_home || f->lexical_super ||
            (f->home && f->id != f->home->constructor_id));
        c.eval_env = em_load_at(&c.em, capture, slot * sizeof(Item), MIR_T_I64, "retained_eval_environment");
        root_value(&c, c.eval_env, JIT_VALUE_RAW_GC_POINTER);
    }
    if (f->ast) {
        c.strict = f->ast->has_use_strict_directive || (f->ast->vars && f->ast->vars->strict);
        if (f->observes_receiver && !f->home && f->ast->node_type != AST_NODE_ARROW_FUNC &&
                !f->ast->has_use_strict_directive && !(f->ast->vars && f->ast->vars->strict)) {
            MIR_label_t ready = label(&c), global = label(&c), object = label(&c);
            branch(&c, MIR_BEQ, global, reg(&c, c.receiver), integer(&c, ITEM_JS_UNDEFINED));
            branch(&c, MIR_BNE, object, reg(&c, c.receiver), integer(&c, ITEM_NULL));
            put_label(&c, global);
            MIR_reg_t slots = em_load_at(&c.em, c.unit, offsetof(MvpLmdProgram, slots), MIR_T_I64, "program_slots");
            move(&c, c.receiver, reg(&c, em_load_at(&c.em, slots, p->global_slot * sizeof(Item), MIR_T_I64, "global_receiver")));
            jump(&c, ready); put_label(&c, object);
            // shared runtime callbacks enter here too; sloppy receivers need ToObject.
            MIR_reg_t receiver_type = tag(&c, boxed(&c, c.receiver));
            const TypeId object_types[] = {LMD_TYPE_MAP, LMD_TYPE_ARRAY, LMD_TYPE_ARRAY_NUM, LMD_TYPE_FUNC, LMD_TYPE_ERROR};
            for (TypeId type : object_types)
                branch(&c, MIR_BEQ, ready, reg(&c, receiver_type), integer(&c, type));
            branch_virtual_object(&c, receiver_type, ready);
            if (p->primitives) {
                MIR_reg_t wrapped = em_call_2(&c.em, "mvp_lmd_box_primitive", MIR_T_I64,
                    MIR_T_I64, reg(&c, c.receiver), MIR_T_I64, integer(&c, ITEM_JS_UNDEFINED), true);
                check_error(&c, wrapped); move(&c, c.receiver, reg(&c, wrapped));
            } else fail(&c, LMD_MVP_CAPABILITY, (AstNode*)f->ast);
            put_label(&c, ready);
        }
        if (f->lexical_receiver) {
            MIR_reg_t env = em_load_at(&c.em, c.self, offsetof(Function, closure_env), MIR_T_I64, "closure_env");
            c.receiver_cell = em_load_at(&c.em, env, 0, MIR_T_I64, "receiver_cell");
            root_value(&c, c.receiver_cell, JIT_VALUE_BOXED_ITEM);
        } else if (f->receiver_captured) {
            c.receiver_cell = em_call_1(&c.em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64, integer(&c, 2), true);
            check_error(&c, c.receiver_cell); boxed(&c, c.receiver_cell, K_ARRAY);
            array_index_write(&c, {NULL, boxed(&c, c.receiver_cell, K_ARRAY), constant(&c, 0)}, boxed(&c, c.receiver), true);
            array_index_write(&c, {NULL, boxed(&c, c.receiver_cell, K_ARRAY), constant(&c, 1)}, boxed(&c, c.new_target), true);
        }
        NameScope* names = f->ast->vars && f->ast->vars->parent && f->ast->vars->parent->is_function_name_scope
            ? f->ast->vars->parent : NULL;
        // default-parameter closures must capture the initialized immutable self binding.
        scope_initialize(&c, names);
        for (int parameter = 0; parameter < p->bindings->length; parameter++) {
            LmdBinding* b = (LmdBinding*)p->bindings->data[parameter];
            if (b->owner != f || !b->entry->is_parameter) continue;
            if (b->captured) initialize_capture(&c, b, false);
            if (f->complex_params) write_binding(&c, b, boxed(&c, constant(&c, ITEM_JS_TDZ)), b->entry->node, true);
        }
        if (f->arguments_binding) {
            LmdValue cells = boxed(&c, constant(&c, ITEM_NULL), K_NULL);
            if (f->mapped_arguments) {
                MIR_reg_t table = em_call_1(&c.em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64,
                    integer(&c, ast_linked_node_count(f->ast->params)), true);
                check_error(&c, table); cells = boxed(&c, table, K_ARRAY);
                int index = 0;
                for (AstNode* a = f->ast->params; a; a = a->next, index++) {
                    NameEntry* entry = js_ast_parameter_binding_identifier(a)->entry;
                    bool last = true;
                    for (AstNode* next = a->next; next; next = next->next)
                        if (js_ast_parameter_binding_identifier(next)->entry == entry) last = false;
                    if (last) array_index_write(&c, {NULL, cells, constant(&c, index)},
                        boxed(&c, binding_cell(&c, binding(p, entry)), K_ARRAY), true);
                }
            }
            LmdBinding* b = f->arguments_binding;
            if (b->captured) initialize_capture(&c, b, false);
            MIR_reg_t object = em_call_5(&c.em, "mvp_lmd_arguments_new", MIR_T_I64,
                MIR_T_I64, reg(&c, c.self), MIR_T_P, reg(&c, c.arguments), MIR_T_I64, reg(&c, c.argc),
                MIR_T_I64, reg(&c, cells.reg), MIR_T_I64, integer(&c, !f->mapped_arguments), true);
            check_error(&c, object);
            write_binding(&c, b, boxed(&c, object, K_OBJECT), (AstNode*)f->ast, true);
        }
        MIR_reg_t parameter_env = 0;
        if (f->eval_environment && f->parameter_expressions) {
            eval_scope_enter(&c, f->ast->vars, false, JS_INTERP_ENV_PARAMETERS);
            parameter_env = c.eval_env;
        }
        c.parameter_initializer = f->eval_environment;
        uint64_t i = 0;
        for (AstNode* a = f->ast->params; a; a = a->next, i++) {
            AstNode* pattern = js_ast_parameter_pattern(a);
            AstIdentNode* id = js_ast_parameter_binding_identifier(a);
            LmdBinding* b = id ? binding(p, id->entry) : NULL;
            if (pattern->node_type == AST_NODE_REST_ELEMENT || pattern->node_type == AST_NODE_SPREAD) {
                MIR_reg_t rest = em_call_1(&c.em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64, integer(&c, 0), true);
                check_error(&c, rest); LmdValue array = boxed(&c, rest, K_ARRAY);
                MIR_reg_t index = constant(&c, i);
                MIR_label_t start = label(&c), done = label(&c);
                put_label(&c, start); branch(&c, MIR_UBGE, done, reg(&c, index), reg(&c, c.argc));
                MIR_reg_t address = op(&c, MIR_ADD, reg(&c, c.arguments),
                    reg(&c, op(&c, MIR_MUL, reg(&c, index), integer(&c, sizeof(Item)))));
                MIR_reg_t value = em_load_at(&c.em, address, 0, MIR_T_I64, "rest_argument");
                array_index_write(&c, {NULL, array, op(&c, MIR_SUB, reg(&c, index), integer(&c, i))}, boxed(&c, value), true);
                move(&c, index, reg(&c, op(&c, MIR_ADD, reg(&c, index), integer(&c, 1)))); jump(&c, start);
                put_label(&c, done);
                if (b) write_binding(&c, b, array, a, true);
                else bind_pattern(&c, ((JsSpreadElementNode*)pattern)->argument, array, true);
                continue;
            }
            if (f->direct_args) {
                MIR_reg_t value = MIR_reg(p->mir, f->signature[i + 2].name, c.em.func);
                write_binding(&c, b, b->native ? LmdValue{value, b->kinds, false, 0, b->integer, b->range}
                    : boxed(&c, value, b->kinds), a, true);
                continue;
            }
            MIR_reg_t value = em_new_reg(&c.em, "parameter", MIR_T_I64);
            if (f->closed_calls && !(b->kinds & K_UNDEFINED)) {
                move(&c, value, reg(&c, em_load_at(&c.em, c.arguments, i * sizeof(Item), MIR_T_I64, "argument")));
            } else {
                MIR_label_t absent = label(&c), done = label(&c);
                branch(&c, MIR_UBLE, absent, reg(&c, c.argc), integer(&c, i));
                move(&c, value, reg(&c, em_load_at(&c.em, c.arguments, i * sizeof(Item), MIR_T_I64, "argument")));
                jump(&c, done); put_label(&c, absent); move(&c, value, integer(&c, ITEM_JS_UNDEFINED));
                put_label(&c, done);
            }
            if (js_ast_parameter_default_value(a)) {
                bind_pattern(&c, a, boxed(&c, value), true); continue;
            }
            if (b) write_binding(&c, b, boxed(&c, value, b->kinds), a, true);
            else bind_pattern(&c, a, boxed(&c, value), true);
        }
        c.parameter_initializer = false;
        if (f->ast->is_generator && !mvp_lmd_generator_lazy_parameters(f->ast)) {
            MIR_reg_t parked = em_call_2(&c.em, f->ast->is_async ? "js_gen_park" : "mvp_lmd_generator_park", MIR_T_I64,
                MIR_T_I64, integer(&c, ITEM_JS_UNDEFINED), MIR_T_I64, integer(&c, f->ast->is_async ? 0 : 1), true);
            check_error(&c, parked);
        }
        AstBlockNode* body = f->ast->body->node_type == AST_NODE_BLOCK ? (AstBlockNode*)f->ast->body : NULL;
        // hoisted declarations can close over body lexicals before their initialization.
        scope_capture_initialize(&c, f->ast->vars, parameter_env != 0);
        if (body && body->vars != f->ast->vars) scope_capture_initialize(&c, body->vars);
        eval_scope_enter(&c, f->ast->vars, false,
            parameter_env ? JS_INTERP_ENV_BODY_VARS : JS_INTERP_ENV_ORDINARY);
        if (parameter_env) {
            MIR_reg_t initialized = em_call_3(&c.em, "mvp_lmd_dynamic_initialize_body", MIR_T_I64,
                MIR_T_P, reg(&c, c.unit), MIR_T_P, reg(&c, c.eval_env), MIR_T_P, reg(&c, parameter_env), true);
            check_error(&c, initialized);
        }
        if (body) eval_scope_enter(&c, body->vars);
        scope_initialize(&c, f->ast->vars, false);
        if (body) scope_initialize(&c, body->vars, false);
        if (f->numeric_region && (f->numeric_region->loops ||
                (f->numeric_region->count >= 2 &&
                 (f->numeric_region->nodes >= 64 || f->numeric_region->allocates)))) {
            MIR_label_t generic = label(&c);
            LmdInlineFrame region = {}; region.function = f; region.region = f->numeric_region;
            region.self = c.self; region.receiver = c.receiver;
            LmdValue values[8]; int count = 0;
            for (AstNode* param = f->ast->params; param; param = param->next)
                values[count++] = read_binding(&c, binding(p, js_ast_parameter_binding_identifier(param)->entry), param);
            guard_numeric_region(&c, region, values, count, generic);
            LmdInlineBody fast = {body ? NULL : f->ast->body, body ? body->statements : NULL, NULL, body != NULL};
            bool guarded = false;
            return_value(&c, inline_call_body(&c, region, fast, NULL, values, count, generic, &guarded));
            put_label(&c, generic);
        }
        if (f->ast->body->node_type == AST_NODE_BLOCK) {
            statements(&c, body->statements);
            if (falls_through(f->ast->body)) return_value(&c, expression(&c, NULL));
        } else return_value(&c, expression(&c, f->ast->body));
    } else {
        c.strict = p->source_module || ((AstScript*)p->frontend->ast_root)->has_use_strict_directive;
        if (f->eval_environment && f->receiver_captured) {
            c.receiver_cell = em_call_1(&c.em, "mvp_lmd_array_new", MIR_T_I64, MIR_T_I64, integer(&c, 2), true);
            check_error(&c, c.receiver_cell); boxed(&c, c.receiver_cell, K_ARRAY);
            MIR_reg_t receiver = p->source_module ? constant(&c, ITEM_JS_UNDEFINED) :
                em_load_at(&c.em, module_slots(&c), p->global_slot * sizeof(Item), MIR_T_I64, "global_lexical_this");
            array_index_write(&c, {NULL, boxed(&c, c.receiver_cell, K_ARRAY), constant(&c, 0)}, boxed(&c, receiver), true);
            array_index_write(&c, {NULL, boxed(&c, c.receiver_cell, K_ARRAY), constant(&c, 1)}, boxed(&c, constant(&c, ITEM_JS_UNDEFINED)), true);
        }
        if (p->source_module) {
            MIR_label_t body = label(&c);
            branch(&c, MIR_BEQ, body, reg(&c, c.argc), integer(&c, 0));
            scope_initialize(&c, ((AstScript*)p->frontend->ast_root)->global_vars);
            // instantiation and evaluation enter separately but retain the same module record.
            if (f->eval_environment)
                em_store_at(&c.em, module_slots(&c), p->module_eval_slot * sizeof(Item), MIR_T_I64, c.eval_env);
            LmdBinding* default_binding = binding(p, &p->source_module->default_entry);
            if (default_binding) {
                AstNode* declaration = p->source_module->default_declaration;
                LmdFunction* function = declaration && declaration->node_type == AST_NODE_FUNC ? ::function(p, declaration) : NULL;
                write_binding(&c, default_binding, function ? new_function(&c, function) :
                    boxed(&c, constant(&c, ITEM_JS_TDZ)), declaration, true);
            }
            jump(&c, frame->return_label); put_label(&c, body);
            if (f->eval_environment)
                move(&c, c.eval_env, reg(&c, em_load_at(&c.em, module_slots(&c),
                    p->module_eval_slot * sizeof(Item), MIR_T_I64, "module_eval_environment")));
            statements(&c, ((AstScript*)p->frontend->ast_root)->body);
            move(&c, frame->return_reg, integer(&c, ITEM_JS_UNDEFINED));
        } else statement(&c, p->frontend->ast_root);
        jump(&c, frame->return_label);
    }
    put_label(&c, frame->return_label);
    emit_return(&c);
    frame->fixed_root_slots = c.argument_count;
    MirRootWriteBackResult roots = {};
    if (!em_finalize_semantic_root_write_back(&c.em, frame->root_base, frame->anchor, false, 0,
        &frame->gc_candidates, &frame->gc_candidate_count, &frame->gc_candidate_capacity,
        &frame->gc_candidate_by_reg, &frame->gc_candidate_by_reg_capacity,
        frame->gc_call_sites, frame->gc_call_site_count, &roots, f->name)) {
        mvp_lmd_program_diagnostic(p, (AstNode*)f->ast, "root planning failed");
    }
    frame->root_slot_count = roots.stable_slots + roots.scratch_slots;
    frame->root_store_count = roots.inserted_stores;
    if (c.argument_fixup) c.argument_fixup->ops[2].u.i = (int64_t)frame->root_slot_count * sizeof(Item);
    frame->root_slot_count += c.argument_count;
    em_finalize_scalar_homes(&c.em);
    em_finalize_frame_prologue(&c.em, frame->plan.entry_mode,
        offsetof(Context, side_root_top), offsetof(Context, side_root_limit),
        offsetof(Context, side_number_top), offsetof(Context, side_number_limit),
        offsetof(Context, side_root_commit_limit), offsetof(Context, side_number_commit_limit));
    // reservation/stack failure has no frame to unwind and allocates nothing.
    emit_return(&c, true);
    em_finalize_function_metadata(&c.em);
    *instruction_count = c.em.last_function.mir_instruction_count;
    if (p->frontend->pass_timing.enabled) {
        // correlate the shared MIR telemetry/address map with immutable source spans.
        String* name = f->ast ? f->ast->name : NULL;
        log_notice("js-mvp-function: function=%s name=%.*s start=%u end=%u instructions=%u roots=%u homes=%u",
            f->name, name ? (int)name->len : 0, name ? name->chars : "",
            f->ast ? f->ast->source_span.start_byte : 0, f->ast ? f->ast->source_span.end_byte : 0,
            c.em.last_function.mir_instruction_count, c.em.last_function.root_slot_count,
            c.em.last_function.scalar_home_count);
    }
    MIR_finish_func(p->mir);
    em_frame_dispose(&c.em);
    return !p->diagnostic[0];
}
static Item mvp_lmd_prepare_global_vars(MvpLmdProgram* program, NameScope* scope) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> global(roots, program->slots[program->global_slot]);
    if (get_type_id(global.get()) != LMD_TYPE_MAP || global.get().map->map_kind != MAP_KIND_PLAIN) return ItemNull;
    // mixed function/Annex B declarations retain their ordered descriptor operations.
    for (NameEntry* entry = scope ? scope->first : NULL; entry; entry = entry->next)
        if (entry->is_annex_b_companion || (entry->node && entry->node->node_type == AST_NODE_FUNC)) return ItemNull;
    int capacity = scope && scope->declarations ? scope->declarations->entry_count : 0;
    if (!capacity) return ItemNull;
    auto** names = (String**)pool_alloc(program->frontend->pool, capacity * sizeof(String*));
    if (!names) return ItemError;
    int count = 0;
    for (NameEntry* entry = scope->first; entry; entry = entry->next) {
        LmdBinding* local = binding(program, entry);
        if (!local || local->intrinsic || entry->is_lexical) continue;
        if (!typemap_hash_lookup_key((TypeMap*)global.get().map->type, entry->name)) names[count++] = entry->name;
    }
    // the preceding declaration checks prove extensibility; scope entries are unique and own keys are absent.
    if (!count) return ItemNull;
    if (!map_put_undefined_unique_absent_bulk_heap(global.get().map, names, count, runtime_shape_tree(), 0)) return ItemError;
    // MVP descriptors live in shape flags on the ordinary packed carrier, without a legacy DESC map kind.
    for (int i = 0; i < count; i++)
        typemap_hash_lookup_key((TypeMap*)global.get().map->type, names[i])->flags |= JSPD_NON_CONFIGURABLE;
    return ItemNull;
}
static Item mvp_lmd_prepare_script_bindings(MvpLmdProgram* program) {
    NameScope* scope = ((AstScript*)program->frontend->ast_root)->global_vars;
    // check every declaration before publishing any cell or global property.
    for (int pass = 0; pass < 2; pass++) {
        if (pass) {
            Item status = mvp_lmd_prepare_global_vars(program, scope);
            if (item_is_error(status)) return status;
        }
        for (NameEntry* entry = scope ? scope->first : NULL;
                entry; entry = entry->next) {
            LmdBinding* local = binding(program, entry);
            // implicit writes are analysis facts; every source declaration still needs its binding.
            if (!local || local->intrinsic) continue;
            if (entry->is_annex_b_companion) {
                if (!pass) continue;
                Item available = mvp_lmd_dynamic_global(program, Item{.item = s2it(entry->name)},
                    Item{.item = ITEM_TRUE}, JS_INTERP_HOST_CHECK_DECLARE | JS_INTERP_HOST_SCRIPT, false);
                if (item_is_error(available)) return available;
                if (available.item != ITEM_TRUE) continue;
            }
            bool function = entry->node && entry->node->node_type == AST_NODE_FUNC && !entry->is_annex_b_companion;
            if (pass && entry->is_lexical) continue;
            int operation = entry->is_lexical ? JS_INTERP_HOST_CHECK_DECLARE_LEXICAL :
                function ? (pass ? JS_INTERP_HOST_DECLARE_FUNCTION : JS_INTERP_HOST_CHECK_DECLARE_FUNCTION) :
                pass ? JS_INTERP_HOST_DECLARE : JS_INTERP_HOST_CHECK_DECLARE;
            Item result = mvp_lmd_dynamic_global(program, Item{.item = s2it(entry->name)},
                Item{.item = ITEM_JS_UNDEFINED}, operation | JS_INTERP_HOST_SCRIPT, false);
            if (item_is_error(result)) return result;
        }
    }
    program->script_published = true;
    program->script_bindings_pending = false;
    return ItemNull;
}
static Item mvp_lmd_publish_script_lexicals(MvpLmdProgram* program) {
    JsGlobalEnvironment* environment = mvp_lmd_dynamic_global_environment(program);
    if (!environment) return ItemError;
    NameScope* scope = ((AstScript*)program->frontend->ast_root)->global_vars;
    for (NameEntry* entry = scope ? scope->first : NULL; entry; entry = entry->next) {
        LmdBinding* local = binding(program, entry);
        if (!local || local->intrinsic || !entry->is_lexical) continue;
        // generated code and dynamic lookup share the already-rooted unit slot or capture cell.
        if (!js_global_environment_link_storage(environment, Item{.item = s2it(entry->name)},
                entry->is_const, program->slots, program->slot_count, local->slot, local->captured))
            return ItemError;
    }
    return ItemNull;
}
static thread_local StrBuf* mvp_lmd_code_writer;
static thread_local bool mvp_lmd_code_write_failed;
static StrBuf* mvp_lmd_code_image(MIR_context_t mir) {
    StrBuf* image = strbuf_new();
    if (!image) return NULL;
    StrBuf* previous = mvp_lmd_code_writer;
    bool previous_failed = mvp_lmd_code_write_failed;
    mvp_lmd_code_writer = image;
    mvp_lmd_code_write_failed = false;
    MIR_write_with_func(mir, [](MIR_context_t, uint8_t byte) -> int {
        size_t before = mvp_lmd_code_writer->length;
        strbuf_append_char(mvp_lmd_code_writer, (char)byte);
        if (mvp_lmd_code_writer->length == before + 1) return byte;
        mvp_lmd_code_write_failed = true;
        return EOF;
    });
    mvp_lmd_code_writer = previous;
    if (mvp_lmd_code_write_failed) { strbuf_free(image); image = NULL; }
    mvp_lmd_code_write_failed = previous_failed;
    return image;
}
static void timed_codegen_interface(MIR_context_t ctx, MIR_item_t item) {
    uint64_t before = time_now_us();
    MIR_set_gen_interface(ctx, item);
    log_notice("js-mvp-codegen: function=%s us=%llu", item ? item->u.func->name : "<link-finish>",
        (unsigned long long)(time_now_us() - before));
}
static bool process_stdio_only(MvpLmdProgram* p, bool existing_global, const MvpLmdHost* host,
    bool require_closed_keys = true);
static void plan_native_host_uses(MvpLmdProgram* p) {
    if (!p->native_host_values || !p->execution_owner || p->source_module) return;
    // retaining the complete process surface for unknown keys does not make
    // its unescaped native carriers reachable in unrelated functions.
    p->closed_stdio = process_stdio_only(p, program_has_existing_global(p), p->execution_owner->host, false);
    if (!p->closed_stdio) return;
    // unobserved direct writes share the canonical kernel without allocating the process namespace.
    p->direct_stdio = process_stdio_only(p, program_has_existing_global(p), p->execution_owner->host);
    if (p->direct_stdio) {
        int argc = 0;
        const char* const* argv = js_process_bootstrap_arguments(&argc);
        const MvpLmdHost* host = p->execution_owner->host;
        // custom embedder arguments still require publication into the canonical process state.
        p->direct_stdio = host->argc == argc && host->argv == argv;
    }
    // the stream proof forbids escaping host values. Only functions containing
    // those source reads need native carrier/call guards, including when inlined.
    const AstIndex* tree = &p->frontend->ast_index;
    for (AstNodeId i = 0; i < tree->count; i++) {
        LmdBinding* binding = p->intrinsic_uses[i];
        if (!binding || binding->intrinsic != I_PROCESS) continue;
        AstNode* owner = tree->nodes[i];
        LmdFunction* active = NULL;
        while (owner && !(active = function(p, owner))) owner = ast_index_parent(tree, owner);
        if (!active) active = (LmdFunction*)p->functions->data[0];
        active->uses_process = true;
        // an escaping writer must observe later mutations of the canonical stream.
        if (active->ast && !active->closed_calls) p->direct_stdio = false;
    }
}
static int lower_pass(void* opaque) {
    MvpLmdProgram* p = (MvpLmdProgram*)opaque;
    bool timing = p->frontend->pass_timing.enabled;
    uint64_t started = timing ? time_now_us() : 0;
    // creation facts depend on the definition, not the fresh closure's identity or realm.
    for (int i = 1; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        AstNode* parent = ast_index_parent(&p->frontend->ast_index, (AstNode*)f->ast);
        f->home_slot = f->object_home || f->lexical_super ? function_capture_count(f) + 1 : 0;
        f->non_constructible = f->object_home || f->ast->node_type == AST_NODE_ARROW_FUNC ||
            f->ast->is_generator || f->ast->is_async ||
            (parent && parent->node_type == AST_NODE_PROPERTY && (((AstPropertyNode*)parent)->method ||
                ((AstPropertyNode*)parent)->is_getter || ((AstPropertyNode*)parent)->is_setter));
        if (f->home) {
            AstMethodNode* method = (AstMethodNode*)f->ast;
            f->constructor = method->kind == AstMethodNode::JS_METHOD_CONSTRUCTOR;
            f->static_method = method->static_method;
            f->non_constructible = !f->constructor;
        }
    }
    p->global_bindings_exposed = global_bindings_are_exposed(p);
    plan_fixed_global_bindings(p);
    plan_native_host_uses(p);
    for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        bool primitives = false;
        if (node->node_type == AST_NODE_MEMBER_EXPR || node->node_type == AST_NODE_INDEX_EXPR) {
            AstFieldNode* method = (AstFieldNode*)node;
            String* name = member_spelling(method);
            if (!p->function_prototype_observed &&
                    (named(name, "caller") || named(name, "arguments") || named(name, "constructor")) &&
                    (kind(p, method->object) & K_FUNCTION)) {
                // constructor metadata needs the Function prototype even when
                // no dynamic source is invoked; ordinary objects keep their plan.
                bool had_library = p->library_active;
                mvp_lmd_activate_library(p, node, false); p->function_prototype_observed = true;
                if (!had_library) plan_library_shapes(p);
                if (p->diagnostic[0]) return false;
            }
            // shared spellings such as Vector.at/Array.concat must not disable unrelated direct string calls.
            primitives = name && mvp_lmd_builtin_method(name, LMD_TYPE_STRING) >= LMD_METHOD_STRING_CONCAT &&
                (kind(p, method->object) & K_STRING);
            AstNode* parent = ast_index_parent(&p->frontend->ast_index, node);
            unsigned receivers = kind(p, method->object);
            constexpr unsigned primitive_receivers = K_STRING | K_NUMBER | K_BOOL | K_BIGINT | K_SYMBOL;
            if (!p->primitives && name && (receivers & primitive_receivers) &&
                    !(receivers & ~(primitive_receivers | K_NULL | K_UNDEFINED))) {
                // a named primitive read outside the direct catalog needs its realm prototype,
                // including absent names; preserve native string indices and direct method calls.
                const struct { unsigned kind; TypeId type; } families[] = {
                    {K_STRING, LMD_TYPE_STRING}, {K_NUMBER, LMD_TYPE_FLOAT}, {K_BOOL, LMD_TYPE_BOOL},
                    {K_BIGINT, LMD_TYPE_DECIMAL}, {K_SYMBOL, LMD_TYPE_SYMBOL}
                };
                bool called = parent && parent->node_type == AST_NODE_CALL_EXPR &&
                    ((AstCallNode*)parent)->callee == node;
                for (const auto& family : families) {
                    if (!(receivers & family.kind)) continue;
                    bool indexed = family.kind == K_STRING && mvp_lmd_string_key(name) >= -1;
                    if (!indexed && !(called && mvp_lmd_builtin_method(name, family.type))) primitives = true;
                }
            }
            if (parent && parent->node_type == AST_NODE_UNARY && ((AstUnaryNode*)parent)->op == OPERATOR_JS_DELETE)
                primitives |= (kind(p, method->object) & (K_STRING | K_NUMBER | K_BOOL | K_BIGINT | K_SYMBOL)) != 0;
            if (!p->primitives && !name && method->computed && (kind(p, method->object) & K_STRING)) {
                AstNode* path[48];
                if (!p->library && (kind(p, method->property) & (K_STRING | K_OBJECT | K_ARRAY | K_FUNCTION | K_MAP))) {
                    // the existing numeric-affix proof needs the native property inventory, not runtime prototypes.
                    plan_library_shapes(p, true);
                    if (p->diagnostic[0]) return false;
                }
                primitives = !primitive_property_key(p, method->property, path);
            }
        } else if (node->node_type == AST_NODE_CALL_EXPR) {
            AstCallNode* call = (AstCallNode*)node;
            if (call->callee->node_type != AST_NODE_MEMBER_EXPR) continue;
            AstFieldNode* method = (AstFieldNode*)call->callee;
            LmdBinding* owner = method->object->node_type == AST_NODE_IDENT ? identifier_binding(p, (AstIdentNode*)method->object) : NULL;
            String* name = member_spelling(method);
            primitives = owner && owner->intrinsic == I_OBJECT && (named(name, "hasOwn") || named(name, "keys") ||
                named(name, "values") || named(name, "entries")) &&
                (kind(p, call->arguments) & ~(K_OBJECT | K_MAP | K_FUNCTION | K_ARRAY | K_TYPED_ARRAY));
        }
        if (primitives && !p->primitives) {
            // boxing is needed only for possible primitive receivers; plain projections retain their ABI.
            log_debug("js mvp primitive admission: builtin metadata at byte %u", node->source_span.start_byte);
            mvp_lmd_activate_library(p, node); p->primitives = true; plan_library_shapes(p);
        }
    }
    if (!p->property_callbacks && !fixed_prototype_setup(p)) {
        p->property_callbacks = p->array_method_overrides = p->map_method_overrides = p->primitive_method_overrides = true;
    }
    if (!p->property_callbacks) {
        for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
            AstNode* node = p->frontend->ast_index.nodes[i];
            bool callbacks = false;
            if (node->node_type == AST_NODE_PROPERTY) {
                AstPropertyNode* property = (AstPropertyNode*)node;
                AstNode* path[48];
                if (!property->computed || primitive_property_key(p, property->key, path)) continue;
                callbacks = true;
            } else {
                if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) continue;
                AstFieldNode* member = (AstFieldNode*)node;
                AstNode* path[48];
                if (member->computed && !member_spelling(member) && !p->library &&
                        (kind(p, member->property) & (K_STRING | K_OBJECT | K_ARRAY | K_FUNCTION | K_MAP))) {
                    // The key proof needs the same native property inventory as runtime lookup.
                    plan_library_shapes(p, true);
                    if (p->diagnostic[0]) return false;
                }
                if (!member->computed || member_spelling(member) || primitive_property_key(p, member->property, path)) continue;
                // A computed read can expose a prototype or method for a later aliased write/call.
                callbacks = !computed_read_is_observation(p, member);
            }
            // arbitrary string keys can name prototype or coercion hooks through aliases.
            if (callbacks) log_debug("js mvp property admission: semantic dispatch at byte %u", node->source_span.start_byte);
            bool had_library = p->library_active;
            mvp_lmd_activate_library(p, node); p->property_callbacks = callbacks;
            if (callbacks) p->array_method_overrides = p->map_method_overrides = p->primitive_method_overrides = true;
            if (!had_library) plan_library_shapes(p);
            if (p->diagnostic[0]) return false;
            if (callbacks) break;
        }
    }
    // late key/prototype proofs can expose the function family after initial slot planning.
    if (p->generator_functions && p->property_callbacks && !p->generator_function_slot) {
        plan_library_shapes(p);
        if (p->diagnostic[0]) return false;
    }
    for (int i = 0; i < p->classes->length; i++) {
        MvpLmdClass* cls = (MvpLmdClass*)p->classes->data[i];
        if (cls->constructor_id >= 0 && !cls->ast->superclass) {
            LmdFunction* constructor = (LmdFunction*)p->functions->data[cls->constructor_id];
            // parameter initializers can inspect or expose this before the proven body starts.
            cls->reusable_layout = !p->property_callbacks && !cls->initializer_count && !constructor->complex_params &&
                constructor_layout_reusable(p, constructor->ast->body, false, true);
            if (cls->reusable_layout) {
                AstNode* first = ((AstBlockNode*)constructor->ast->body)->statements;
                cls->nullable_initializers = (String**)pool_calloc(p->frontend->pool,
                    ast_linked_node_count(first) * sizeof(String*));
                if (first && !cls->nullable_initializers) {
                    mvp_lmd_program_diagnostic(p, (AstNode*)constructor->ast, "nullable initializer allocation"); return false;
                }
                for (AstNode* n = first; n; n = n->next) {
                    AstAssignNode* assign = (AstAssignNode*)((AstExprStmtNode*)n)->expression;
                    String* name = member_spelling((AstFieldNode*)assign->left);
                    // the last assignment determines whether this field has a literal-null initializer.
                    for (int j = 0; j < cls->nullable_initializer_count; j++)
                        if (named(cls->nullable_initializers[j], name->chars)) {
                            cls->nullable_initializers[j] = cls->nullable_initializers[--cls->nullable_initializer_count];
                            break;
                        }
                    if (assign->right->node_type == AST_NODE_LITERAL &&
                            ((AstLiteralNode*)assign->right)->literal_type == AST_LITERAL_NULL)
                        cls->nullable_initializers[cls->nullable_initializer_count++] = name;
                }
            }
        }
        bool ok = mvp_lmd_plan_callable_shapes(p, cls, 4, JSPD_NON_WRITABLE,
            JSPD_NON_WRITABLE | JSPD_NON_CONFIGURABLE);
        for (AstNode* n = ((AstBlockNode*)cls->ast->body)->statements; n; n = n->next) {
            if (cls->dynamic) break;
            if (n->node_type != AST_NODE_METHOD) continue;
            AstMethodNode* method = (AstMethodNode*)n;
            if (method->kind == AstMethodNode::JS_METHOD_CONSTRUCTOR) continue;
            uint8_t flags = JSPD_NON_ENUMERABLE;
            if (method->kind == AstMethodNode::JS_METHOD_GET || method->kind == AstMethodNode::JS_METHOD_SET)
                continue; // virtual cells are attached to the actual prototype at class evaluation.
            ok &= mvp_lmd_plan_shape_field(p, method->static_method ? &cls->static_shape : &cls->prototype_shape,
                ((AstIdentNode*)method->key)->name, LMD_TYPE_FUNC, flags);
        }
        if (!ok) { mvp_lmd_program_diagnostic(p, (AstNode*)cls->ast, "class shape allocation"); return false; }
        typemap_hash_build(&cls->prototype_shape, p->frontend->pool);
        typemap_hash_build(&cls->static_shape, p->frontend->pool);
    }
    p->objects = arraylist_new(8);
    plan_objects(p->frontend->ast_root, p);
    if (p->diagnostic[0]) return false;
    LmdShapes shapes = {p, NULL, true};
    while (shapes.changed) { shapes.changed = false; shape_walk(p->frontend->ast_root, &shapes); }
    plan_deleted_shapes(p);
    if (p->diagnostic[0]) return false;
    plan_scalar_objects(p);
    // proven unobservable fields feed the existing type/range solver, including accumulator lanes.
    reset_representation_facts(p);
    if (!representation_pass(p) || p->diagnostic[0]) return false;
    for (int i = 1; i < p->functions->length; i++)
        plan_numeric_region(p, (LmdFunction*)p->functions->data[i]);
    for (int i = 1; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        if (!f->numeric_region) plan_numeric_region(p, f, true);
    }
    if (p->diagnostic[0]) return false;
    // unknown array writes can now create holes; proven dense writes retain their old read path.
    for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
        AstNode* n = p->frontend->ast_index.nodes[i];
        AstNode* target = n->node_type == AST_NODE_ASSIGN ? ((AstAssignNode*)n)->left :
            n->node_type == AST_NODE_UNARY && (((AstUnaryNode*)n)->op == OPERATOR_JS_INCREMENT ||
                ((AstUnaryNode*)n)->op == OPERATOR_JS_DECREMENT) ? ((AstUnaryNode*)n)->operand : NULL;
        if (!target || (target->node_type != AST_NODE_MEMBER_EXPR && target->node_type != AST_NODE_INDEX_EXPR)) continue;
        AstFieldNode* field = (AstFieldNode*)target;
        if (!(kind(p, field->object) & K_ARRAY)) continue;
        if (!field->computed) {
            if (named(member_spelling(field), "length")) p->array_holes = true;
            else p->array_named_properties = true;
            continue;
        }
        LmdRange index = range(p, field->property, true);
        LmdArrayFacts array = array_facts(p, field->object);
        // the same conservative write scan proves whether "undefined" can be an own field.
        p->array_named_properties |= kind(p, field->property) != K_NUMBER ||
            index.state != 1 || index.lower < 0 || index.upper >= UINT32_MAX;
        p->array_holes |= !(index.state == 1 && array.length.state == 1 && index.lower >= 0 && index.upper <= array.length.lower) &&
            !dense_append_loop(p, field, n);
    }
    p->excludes_sparse_arrays = unit_excludes_sparse_arrays(p);
    if (!p->excludes_sparse_arrays && !p->property_callbacks && !p->global_reflection && !p->iterators && !p->symbols)
        for (int i = 0; i < p->bindings->length; i++) {
            LmdBinding* binding = (LmdBinding*)p->bindings->data[i];
            binding->dense_array_storage = unit_excludes_sparse_arrays(p, binding);
        }
    // fixed property lookup can still reach an ordinary own coercion method; audit those definitions separately.
    p->coercion_callbacks |= p->property_callbacks || p->global_reflection || p->iterators || p->symbols;
    for (AstNodeId i = 0; !p->coercion_callbacks && i < p->frontend->ast_index.count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        String* name = node->node_type == AST_NODE_PROPERTY ? property_spelling(
            ((AstPropertyNode*)node)->key, ((AstPropertyNode*)node)->computed) :
            node->node_type == AST_NODE_METHOD ? property_spelling(((AstMethodNode*)node)->key, ((AstMethodNode*)node)->computed) :
            node->node_type == AST_NODE_FIELD ? property_spelling(((AstClassFieldNode*)node)->key, ((AstClassFieldNode*)node)->computed) :
            node->node_type == AST_NODE_MEMBER_EXPR || node->node_type == AST_NODE_INDEX_EXPR ? member_spelling((AstFieldNode*)node) : NULL;
        if (named(name, "toString") || named(name, "valueOf") || named(name, "join")) p->coercion_callbacks = true;
    }
    p->import_cache = em_import_cache_new(32);
    uint64_t planned = timing ? time_now_us() : 0;
    p->mir = MIR_init(); p->module = MIR_new_module(p->mir, "js_mvp_lmd");
    MIR_type_t result_type = MIR_T_I64;
    int entry_arity = p->receiver_abi ? 7 : 5;
    MIR_var_t arguments[7]; memcpy(arguments, entry_arguments, entry_arity * sizeof(MIR_var_t));
    p->entry.proto = MIR_new_proto_arr(p->mir, "mvp_lmd_signature", 1, &result_type, entry_arity, arguments);
    p->entry.audit = (JitImportMetadata)AUDIT(JIT_EFFECT_MAY_GC, SCALAR,
        ARG(0,RAW_PTR)|ARG(1,RAW_PTR)|ARG(2,RAW_PTR)|ARG(3,SCALAR)|ARG(4,ITEM));
    if (p->receiver_abi) p->entry.audit.arg_classes |= ARG(5,ITEM)|ARG(6,ITEM);
    em_normalize_import_call(&p->entry, MIR_T_I64, entry_arity, arguments, 1);
    for (int i = 0; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        f->forward = MIR_new_forward(p->mir, f->name);
        // closed nonnumeric results never need a pending scalar payload or a caller number home.
        ScalarReturnClass scalar = f->native || (f->closed_calls && !(f->returns & K_NUMBER))
            ? SCALAR_RETURN_NONE : SCALAR_RETURN_F64;
        f->return_abi.shape = em_return_shape(f->native, f->native, scalar);
        f->return_abi.companion = em_companion_transport(f->return_abi.shape, !f->native);
        f->return_abi.normal = {f->native ? (f->returns == K_NUMBER ? (f->integer ? LMD_TYPE_INT : LMD_TYPE_FLOAT) : LMD_TYPE_BOOL) : LMD_TYPE_ANY,
            f->native ? (f->returns == K_NUMBER ? (f->integer ? VALUE_REP_INT_LANE : VALUE_REP_F64) : VALUE_REP_I64) : VALUE_REP_ITEM,
            scalar};
        if (f->native) {
            f->return_abi.error_lane = FN_ERROR_LANE_CONTEXT_ITEM;
            f->return_abi.error = {LMD_TYPE_ERROR, VALUE_REP_ITEM, SCALAR_RETURN_NONE};
        }
        if (f->direct_args) {
            MIR_type_t types[LAMBDA_MAX_FUNCTION_ARGS] = {MIR_T_P, MIR_T_P};
            uint64_t classes = ARG(0,RAW_PTR) | ARG(1,RAW_PTR);
            f->arity = 2;
            for (AstNode* a = f->ast->params; a; a = a->next) {
                LmdBinding* b = binding(p, js_ast_parameter_binding_identifier(a)->entry);
                types[f->arity] = b->native && b->kinds == K_NUMBER && !b->integer ? MIR_T_D : MIR_T_I64;
                classes |= b->native ? ARG(f->arity, SCALAR) : ARG(f->arity, ITEM); f->arity++;
            }
            mir_prepare_call_args(f->signature, types, f->arity);
            f->signature[0].name = "runtime"; f->signature[1].name = "unit";
            MIR_type_t results[] = {f->native && f->returns == K_NUMBER && !f->integer ? MIR_T_D : MIR_T_I64, MIR_T_I64};
            char name[64]; snprintf(name, sizeof(name), "%s_signature", f->name);
            f->entry.proto = MIR_new_proto_arr(p->mir, name, em_return_nres(f->return_abi.companion), results, f->arity, f->signature);
            f->entry.audit = (JitImportMetadata)AUDIT(JIT_EFFECT_MAY_GC, SCALAR, classes);
            em_normalize_import_call(&f->entry, results[0], f->arity, f->signature, em_return_nres(f->return_abi.companion));
            f->entry.call.return_shape = f->return_abi.shape;
            f->entry.call.abi = &f->return_abi;
        } else {
            f->arity = entry_arity; memcpy(f->signature, entry_arguments, entry_arity * sizeof(MIR_var_t));
        }
    }
    bool ok = true;
    uint32_t largest_function_insns = 0;
    for (int i = 0; i < p->functions->length && ok; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        uint64_t before = timing ? time_now_us() : 0;
        uint32_t instruction_count = 0;
        ok = compile_function(p, f, &instruction_count);
        // reuse emission telemetry so link policy never rescans the MIR instruction lists.
        if (instruction_count > largest_function_insns) largest_function_insns = instruction_count;
        if (timing) p->finalized_instructions += instruction_count;
        if (timing) log_notice("js-mvp-emit: function=%s us=%llu", f->name,
            (unsigned long long)(time_now_us() - before));
    }
    uint64_t emitted = timing ? time_now_us() : 0;
    MIR_finish_module(p->mir);
    uint64_t finalized = timing ? time_now_us() : 0;
    // The linker mutates MIR. Preserve the entry module's pre-link image
    // when the loader compiles its transitive dependencies afterwards.
    if (!p->source_module || p->source_module->link_root) mir_dump_finalized(p->mir, NULL, false);
    uint64_t prelink = timing ? time_now_us() : 0;
    if (!ok) return false;
    StrBuf* image = p->relocatable ? mvp_lmd_code_image(p->mir) : NULL;
    if (p->relocatable && !image) return false;
    // honor the caller's cold-compilation level, including Test262's explicit O0.
    unsigned int requested_level = g_js_mir_optimize_level;
    if (p->satellite_script && requested_level > 1) requested_level = 1;
    // private class methods pay for optimization on first call, even
    // when their dispatch graph spans many small bodies.
    if (!p->relocatable && p->classes && p->classes->length)
        requested_level = mir_cold_optimize_level(requested_level);
    unsigned int optimize_level = !p->relocatable && requested_level == 2
        ? mir_eager_optimize_level(largest_function_insns, requested_level)
        : mir_native_optimize_level(largest_function_insns, requested_level);
    const MvpLmdCode* cached = p->cached_code;
    if (cached && image && cached->optimize_level == optimize_level &&
            cached->relocation_count == (size_t)p->relocations->length &&
            cached->addresses->length == p->functions->length &&
            cached->image->length == image->length &&
            !memcmp(cached->image->str, image->str, image->length)) {
        // only machine code is shared. The unit's slots, literal storage,
        // shapes, classes, AST and relocation table remain realm-owned.
        strbuf_free(image);
        MIR_finish(p->mir);
        p->code = const_cast<MvpLmdCode*>(cached);
        mvp_lmd_code_retain(p->code);
        p->mir = p->code->mir;
        for (int i = 0; i < p->functions->length; i++)
            ((LmdFunction*)p->functions->data[i])->address = p->code->addresses->data[i];
        log_debug("js-mvp-code-cache: reused %d functions", p->functions->length);
        return true;
    }
    if (cached) log_debug("js-mvp-code-cache: emitted MIR or optimization level changed; compile fresh code");
    MIR_load_module(p->mir, p->module); MIR_gen_init(p->mir); p->linked = true;
    MIR_gen_set_optimize_level(p->mir, optimize_level);
    if (timing) log_notice("js-mvp-link: optimize_level=%u largest_function_insns=%llu",
        optimize_level, (unsigned long long)largest_function_insns);
    // private units retain their MIR context until execution teardown, so
    // dormant bodies can stay lazy. Shared images must finish generation
    // before publication: MIR's generator is mutable and thread-confined.
    bool lazy = !p->relocatable;
    uint64_t linking = timing ? time_now_us() : 0;
    MIR_link(p->mir, lazy ? MIR_set_lazy_gen_interface :
        timing ? timed_codegen_interface : MIR_set_gen_interface, import_resolver);
    uint64_t linked = timing ? time_now_us() : 0;
    for (int i = 0; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        f->address = lazy ? f->item->addr : MIR_gen(p->mir, f->item);
    }
    if (timing) {
        JsCompilerPassTiming& phases = p->frontend->pass_timing;
        phases.forward_declare_us = planned - started;
        phases.mir_lower_us = emitted - planned;
        phases.finalize_us = finalized - emitted;
        phases.prelink_us = linking - prelink;
        phases.link_us = time_now_us() - linking;
    }
    if (timing) log_notice("js-mvp-phases: parse_us=%llu bind_us=%llu validate_us=%llu plan_us=%llu emit_us=%llu finalize_link_codegen_us=%llu address_us=%llu",
        (unsigned long long)p->frontend->pass_timing.parse_build_us,
        (unsigned long long)p->frontend->pass_timing.bind_us,
        (unsigned long long)p->frontend->pass_timing.validate_us,
        (unsigned long long)(planned - started), (unsigned long long)(emitted - planned),
        (unsigned long long)(linked - emitted), (unsigned long long)(time_now_us() - linked));
    jit_log_code_addresses(p->mir);
    if (image) {
        auto* code = (MvpLmdCode*)mem_calloc(1, sizeof(MvpLmdCode), MEM_CAT_EVAL);
        ArrayList* addresses = arraylist_new(p->functions->length);
        if (!code || !addresses) {
            mem_free(code); arraylist_free(addresses); strbuf_free(image); return false;
        }
        for (int i = 0; i < p->functions->length; i++) {
            if (!arraylist_append(addresses, ((LmdFunction*)p->functions->data[i])->address)) {
                mem_free(code); arraylist_free(addresses); strbuf_free(image); return false;
            }
        }
        *code = {{1}, p->mir, image, addresses, (size_t)p->relocations->length, optimize_level};
        p->code = code;
    }
    return true;
}
bool mvp_lmd_compile_unit(MvpLmdProgram* p, const char* source, size_t length, int stage,
        const char* reference) {
    if (!p->frontend) {
    p->failure_phase = MVP_LMD_INTERNAL_FAILURE;
    p->frontend = js_transpiler_create(NULL);
    if (!p->frontend) return false;
    if (length > UINT32_MAX) { mvp_lmd_program_diagnostic(p, NULL, "source is too large"); return false; }
    // retained AST definitions and diagnostics need source storage for the execution's lifetime.
    char* retained = (char*)pool_alloc(p->frontend->pool, length + 1);
    if (!retained) { mvp_lmd_program_diagnostic(p, NULL, "source allocation failed"); return false; }
    memcpy(retained, source, length); retained[length] = '\0';
    p->frontend->strict_js = !p->typescript;
    if (p->typescript) p->frontend->strict_mode = true;
    p->failure_phase = MVP_LMD_PARSE_FAILURE;
    JsParseMode mode = p->source_module ? JS_PARSE_MODULE : JS_PARSE_SCRIPT;
    if (p->typescript) mode = (JsParseMode)(mode | JS_PARSE_TYPESCRIPT);
    if (!js_transpiler_parse_c(p->frontend, retained, length, mode) ||
            p->frontend->has_errors || !p->frontend->ast_root) {
        mvp_lmd_program_diagnostic(p, NULL, "JS parsing or validation failed"); return false;
    }
    if (p->source_module) p->frontend->reference = p->source_module->descriptor->path;
    else if (reference) {
        size_t size = strlen(reference) + 1;
        char* retained_reference = (char*)pool_alloc(p->frontend->pool, size);
        if (!retained_reference) return false;
        memcpy(retained_reference, reference, size);
        p->frontend->reference = retained_reference;
    }
    }
    p->failure_phase = MVP_LMD_ADMISSION_FAILURE;
    // continue the retained frontend schedule; lowering consumes its bound, validated index.
    CompilerPassManager* manager = &p->frontend->pass_manager;
    const CompilerPassSpec passes[] = {
        {"mvp-admit", COMPILER_FACT_FRONTEND | COMPILER_FACT_INDEXED,
            COMPILER_FACT_COLLECTED | COMPILER_FACT_CAPTURES | COMPILER_FACT_ENV_LAYOUT,
            admission_pass, p},
        {"mvp-plan", COMPILER_FACT_COLLECTED | COMPILER_FACT_CAPTURES | COMPILER_FACT_ENV_LAYOUT,
            COMPILER_FACT_INFERRED | COMPILER_FACT_ANALYZED | COMPILER_FACT_PLANNED,
            representation_pass, p},
        {"mvp-lower", COMPILER_FACT_PLANNED,
            COMPILER_FACT_MIR_LOWERED | COMPILER_FACT_FINALIZED | COMPILER_FACT_LINKED,
            lower_pass, p},
    };
    uint32_t count = stage == 0 ? 0 : stage == 1 ? 2 : 3;
    while (p->compilation_stage < count) {
        if (!compiler_pass_manager_add(manager, &passes[p->compilation_stage])) return false;
        p->compilation_stage++;
    }
    return compiler_pass_manager_run(manager, NULL);
}
static bool process_stdio_only(MvpLmdProgram* p, bool existing_global, const MvpLmdHost* host,
        bool require_closed_keys) {
    // only a closed, unobserved stream write can omit the optional process extension.
    if (!host || (host->output && host->output != stdout) || existing_global ||
            p->execution_owner->shared_realm || p->global_reflection || p->dynamic_source ||
            p->coercion_callbacks || p->timers || p->promises) return false;
    bool used = false;
    for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        if (require_closed_keys && (node->node_type == AST_NODE_MEMBER_EXPR ||
                node->node_type == AST_NODE_INDEX_EXPR)) {
            auto* member = (AstFieldNode*)node;
            String* name = member_spelling(member);
            // indirect source constructors and unknown keys can expose the full global.
            if (named(name, "constructor") || (!name && kind(p, member->property) != K_NUMBER)) return false;
        }
        LmdBinding* intrinsic = p->intrinsic_uses[i];
        if (!intrinsic) continue;
        if (intrinsic->intrinsic == I_REQUIRE) return false;
        if (intrinsic->intrinsic != I_PROCESS) continue;
        used = true;
        for (int step = 0; step < 2; step++) {
            AstNode* parent = ast_index_parent(&p->frontend->ast_index, node);
            if (!parent || (parent->node_type != AST_NODE_MEMBER_EXPR &&
                    parent->node_type != AST_NODE_INDEX_EXPR)) return false;
            auto* member = (AstFieldNode*)parent;
            String* name = member_spelling(member);
            if (member->object != node || (step ? !named(name, "write") :
                    !named(name, "stdout") && !named(name, "stderr"))) return false;
            node = parent;
        }
        AstNode* parent = ast_index_parent(&p->frontend->ast_index, node);
        if (!parent || parent->node_type != AST_NODE_CALL_EXPR) return false;
        auto* call = (AstCallNode*)parent;
        if (call->callee != node || !call->arguments || call->arguments->next ||
                call->arguments->node_type == AST_NODE_SPREAD) return false;
    }
    return used;
}
Item mvp_lmd_instantiate_unit(MvpLmdExecution* e, MvpLmdProgram* p, const MvpLmdHost* host) {
    for (int i = 0; p->objects && i < p->objects->length; i++) {
        LmdObjectPlan* plan = (LmdObjectPlan*)p->objects->data[i];
        // ordinary source templates acquire their nominal identity per constructor closure.
        if (plan->constructor && !plan->constructor->home) continue;
        TypeMap* shape = plan->constructor ? &plan->constructor->home->shape : p->roots[0];
        // a declined transition must keep the same prototype family in the private fallback.
        plan->blueprint->nominal = shape->nominal;
        Input* tree = runtime_shape_tree();
        FOR_EACH_MAP_FIELD(plan->blueprint, field) {
            shape = shape && tree ? type_tree_add_map_field_chars(tree, shape,
                field->name->str, field->name->length, field->type->type_id, NULL) : NULL;
        }
        plan->shape = shape ? shape : plan->blueprint;
    }
    MvpLmdRuntimeFacts facts = {};
    if (p->library_runtime) {
        // final AST/facts exclude every route to protocol mutation; observable programs keep raw descriptor checks.
        bool regexp_unobserved = !p->property_callbacks && !p->global_reflection && !p->symbols &&
            !p->dynamic_source && !p->primitive_method_overrides;
        for (AstNodeId i = 0; regexp_unobserved && i < p->frontend->ast_index.count; i++) {
            AstNode* node = p->frontend->ast_index.nodes[i];
            if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) continue;
            AstFieldNode* member = (AstFieldNode*)node;
            String* name = member_spelling(member);
            if (!name) regexp_unobserved = kind(p, member->property) == K_NUMBER;
            else if (named(name, "prototype") || named(name, "constructor") || named(name, "exec") ||
                    js_builtin_catalog_find(JS_BUILTIN_OWNER_REGEXP_ACCESSOR_INTERNAL, name->chars, name->len))
                regexp_unobserved = false;
            for (int legacy = 0; name && regexp_unobserved && js_regexp_legacy_name(legacy); legacy++)
                if (named(name, js_regexp_legacy_name(legacy))) regexp_unobserved = false;
        }
        facts.regexp_protocol_unobserved = regexp_unobserved;
    }
    if (p->host_active || p->timers) {
        for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++)
            if (!p->direct_stdio && p->intrinsic_uses[i] && p->intrinsic_uses[i]->intrinsic == I_PROCESS)
                facts.process_requested = true;
        facts.process_stdio_only = facts.process_requested && process_stdio_only(p, false, host);
    }
    return mvp_lmd_instantiate_runtime(e, p, host, facts);
}
static Item mvp_lmd_enter_unit(MvpLmdProgram* p, bool instantiate = false) {
    LmdFunction* main = (LmdFunction*)p->functions->data[0];
    Item undefined = {.item = ITEM_JS_UNDEFINED};
    typedef Item (*Entry)(Context*, MvpLmdProgram*, Item*, uint64_t, Item);
    typedef Item (*ReceiverEntry)(Context*, MvpLmdProgram*, Item*, uint64_t, Item, Item, Item);
    auto enter = [&]() {
        return p->receiver_abi ? ((ReceiverEntry)main->address)(context, p, NULL, instantiate ? 1 : 0,
            undefined, undefined, undefined) : ((Entry)main->address)(context, p, NULL, instantiate ? 1 : 0, undefined);
    };
    if (!p->source_module && !p->dynamic_source) return enter();
    RuntimeCurrentFileScope file(context, p->frontend->reference);
    if (!p->source_module) return enter();
    RuntimeModuleStateScope module;
    if (!module.activate(p->module_state_id)) return ItemError;
    return enter();
}
static Item mvp_module_error(void* owner, JsSourceModuleError kind, const char*) {
    auto* root = (MvpLmdProgram*)owner;
    int failure = kind == JS_SOURCE_MODULE_SYNTAX ? LMD_MVP_SYNTAX :
        kind == JS_SOURCE_MODULE_REFERENCE ? LMD_MVP_REFERENCE :
        kind == JS_SOURCE_MODULE_TYPE ? LMD_MVP_TYPE :
        kind == JS_SOURCE_MODULE_RANGE ? LMD_MVP_RANGE : LMD_MVP_CAPABILITY;
    if (root->failure_phase == MVP_LMD_INTERNAL_FAILURE)
        root->failure_phase = MVP_LMD_RESOLUTION_FAILURE;
    return mvp_lmd_fail(failure, 0);
}
static Item mvp_module_compile_failure(MvpLmdRealm* realm, MvpLmdProgram* program) {
    MvpLmdProgram* root = realm->program;
    // a handled dynamic-import rejection must not poison the enclosing execution diagnostic.
    if (root->failure_phase != MVP_LMD_RUNTIME_FAILURE) {
        root->failure_phase = program->failure_phase;
        str_copy(root->diagnostic, sizeof(root->diagnostic), program->diagnostic, strlen(program->diagnostic));
    }
    return mvp_lmd_fail(program->failure_phase == MVP_LMD_PARSE_FAILURE ? LMD_MVP_SYNTAX : LMD_MVP_CAPABILITY, 0);
}
static Item mvp_module_prepare(void* owner, JsSourceModuleRecord* record, const char* source, size_t length) {
    auto* realm = mvp_lmd_program_realm((MvpLmdProgram*)owner)->module_controller;
    auto* program = mvp_lmd_new_unit(realm->execution, realm->program);
    if (!program) return ItemError;
    program->source_module = record;
    record->unit = program;
    if (!mvp_lmd_compile_unit(program, source, length, 0)) return mvp_module_compile_failure(realm, program);
    record->script = program->frontend;
    return ItemNull;
}
static Item mvp_module_plan(void* owner, JsSourceModuleRecord* record) {
    auto* realm = mvp_lmd_program_realm((MvpLmdProgram*)owner)->module_controller;
    auto* program = (MvpLmdProgram*)record->unit;
    if (!mvp_lmd_compile_unit(program, NULL, 0, 1)) return mvp_module_compile_failure(realm, program);
    if (!lambda_module_state_reserve(program->module_slot_count, &program->module_state_id)) return ItemError;
    RuntimeModuleStateScope scope;
    if (!scope.activate(program->module_state_id)) return ItemError;
    program->module_state = context->active_module_state;
    for (int index = 0; index < program->bindings->length; index++) {
        auto* binding = (LmdBinding*)program->bindings->data[index];
        if (binding->module_cell) lambda_module_var_store(program->module_state, binding->slot,
            Item{.item = binding->entry->is_lexical ? ITEM_JS_TDZ : ITEM_JS_UNDEFINED});
    }
    return ItemNull;
}
static bool mvp_module_local_binding(void*, JsSourceModuleRecord* record,
        NameEntry* entry, JsResolvedModuleBinding* output) {
    auto* program = (MvpLmdProgram*)record->unit;
    LmdBinding* local = binding(program, entry);
    if (!local || !local->module_cell || !program->module_state) return false;
    *output = {record, entry, program->module_state, local->slot, false};
    return true;
}
static Item mvp_module_link(void* owner, JsSourceModuleRecord* record) {
    auto* realm = mvp_lmd_program_realm((MvpLmdProgram*)owner)->module_controller;
    auto* program = (MvpLmdProgram*)record->unit;
    for (int index = 0; index < record->imports->length; index++) {
        auto* imported = (JsSourceModuleImport*)record->imports->data[index];
        LmdBinding* local = binding(program, imported->local);
        if (!local) return mvp_module_error(owner, JS_SOURCE_MODULE_SYNTAX, "Imported binding has no local cell");
        local->module_import = &imported->resolved;
    }
    const char* source = program->frontend->source;
    size_t length = program->frontend->source_length;
    const char* filename = program->frontend->reference;
    InputCacheScope* cache_scope = NULL;
    const JsModuleMirArtifact* artifact = js_module_mir_cache_lookup(source, length, filename, &cache_scope);
    InputScriptBuildScope build = {};
    if (!artifact && js_module_mir_cache_begin_build(source, length, filename, &build) == INPUT_SCRIPT_BUILD_READY)
        artifact = js_module_mir_cache_lookup(source, length, filename, &cache_scope);
    bool eligible = input_script_cache_mir_enabled(input_manager_global_script_cache());
    if (eligible) {
        program->relocations = arraylist_new(32);
        if (!program->relocations) {
            js_module_mir_cache_complete_build(&build, false, false);
            if (cache_scope) input_script_cache_close_scope(cache_scope);
            return ItemError;
        }
        program->relocatable = true;
        program->cached_code = artifact ? artifact->image.mvp_code : NULL;
    }
    bool compiled = mvp_lmd_compile_unit(program, NULL, 0, 2);
    bool reused = compiled && program->code && program->code == program->cached_code;
    program->cached_code = NULL;
    if (cache_scope) input_script_cache_close_scope(cache_scope);
    cache_scope = NULL;
    // linking the live graph is still mandatory on a code hit. Record exact
    // source generations through the common dependency invalidation service.
    bool dependencies = true;
    for (int i = 0; compiled && i < record->requests->length; i++) {
        auto* request = (JsSourceModuleRequest*)record->requests->data[i];
        JsScript* dependency = request->module->script;
        dependencies &= dependency && js_module_mir_cache_record_dependency(source, length, filename,
            dependency->source, dependency->source_length, request->module->descriptor->path);
    }
    bool published = false;
    if (compiled && program->code && !artifact && dependencies && build.state == INPUT_SCRIPT_BUILD_OWNER) {
        auto* retained = (JsModuleMirArtifact*)mem_calloc(1, sizeof(JsModuleMirArtifact), MEM_CAT_EVAL);
        if (retained) {
            retained->image.mvp_code = program->code;
            mvp_lmd_code_retain(program->code);
            retained->image.mir_ctx = program->code->mir;
            retained->image.entry_func = program->code->addresses->data[0];
            retained->image.owns_compiled_state = true;
            published = js_module_mir_cache_adopt_build(&build, retained, &cache_scope) != NULL;
            if (!published) js_module_mir_artifact_destroy(retained);
        }
    }
    js_module_mir_cache_complete_build(&build, published, false);
    if (cache_scope) input_script_cache_close_scope(cache_scope);
    if (reused) input_script_cache_mark_module_hit(input_manager_global_script_cache());
    if (!compiled) return mvp_module_compile_failure(realm, program);
    return mvp_lmd_instantiate_unit(realm->execution, program, realm->host);
}
static Item mvp_module_instantiate(void*, JsSourceModuleRecord* record) {
    return mvp_lmd_enter_unit((MvpLmdProgram*)record->unit, true);
}
static Item mvp_lmd_module_async_body(Activation* activation, Item) {
    JsOwnedCallActivation call_facts;
    auto* state = (JsAsyncContextStateRecord*)activation_user(activation);
    auto* program = (MvpLmdProgram*)state->state_fn;
    RuntimeCurrentFileScope file(context, state->module_path);
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> ns(roots, js_module_namespace_create(program->source_module));
    if (item_is_error(ns.get())) return ns.get();
    JsModuleNamespaceScope module(ns.get(), true);
    Item result = mvp_lmd_enter_unit(program);
    return item_is_error(result) ? result : Item{.item = ITEM_JS_UNDEFINED};
}
static Item mvp_module_evaluate(void*, JsSourceModuleRecord* record, bool async_frame) {
    auto* program = (MvpLmdProgram*)record->unit;
    MvpLmdRealmScope scope(program);
    return scope.complete(async_frame ? js_async_context_create_module_body(mvp_lmd_module_async_body,
        program, program->frontend, program->module_state_id, record->descriptor->specifier_item, record->descriptor)
        : mvp_lmd_enter_unit(program));
}
static Item mvp_module_import_meta(void* owner, JsSourceModuleRecord* record) {
    auto* realm = mvp_lmd_program_realm((MvpLmdProgram*)owner)->module_controller;
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object(roots, mvp_lmd_object_create(realm->program, ItemNull)), url(roots, ItemNull);
    if (item_is_error(object.get())) return object.get();
    const char* location = jm_document_script_base_url(record->runtime, record->descriptor->path);
    String* copied = heap_strcpy(location ? location : "", location ? strlen(location) : 0);
    if (!copied) return ItemError;
    url.set(Item{.item = s2it(copied)});
    Item written = mvp_lmd_named_set(object.get(), "url", url.get());
    return item_is_error(written) ? written : object.get();
}
static const JsSourceModuleOps mvp_lmd_source_module_ops = {
    mvp_module_prepare, mvp_module_plan, mvp_module_local_binding, mvp_module_link,
    mvp_module_instantiate, mvp_module_evaluate, mvp_lmd_same_value, mvp_module_import_meta, mvp_module_error,
    mvp_lmd_prepare_module_realm,
    [](void*, Item value) { return mvp_lmd_primitive_to_string(value); },
    [](void* owner, Item error) { return mvp_lmd_caught_value(((MvpLmdProgram*)owner)->library, error); },
    [](void* owner, Item value) { return mvp_lmd_dynamic_import_value((MvpLmdProgram*)owner, value, true); }
};
static bool global_alias_stores_are_closed(MvpLmdProgram* p) {
    if (program_has_existing_global(p)) return false;
    const AstIndex* tree = &p->frontend->ast_index;
    bool prefix = true, early_stores = true;
    for (AstNode* statement = ((AstScript*)p->frontend->ast_root)->body;
            statement; statement = statement->next) {
        AstNode* value = statement->node_type == AST_NODE_EXPR_STMT
            ? ((AstExprStmtNode*)statement)->expression : NULL;
        if (global_self_alias_store(p, value)) early_stores &= prefix;
        else if (statement->node_type != AST_NODE_FUNC &&
                (!value || value->node_type != AST_NODE_LITERAL)) prefix = false;
    }
    for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* node = tree->nodes[i];
        AstNode* parent = ast_index_parent(tree, node);
        if (node->node_type == AST_NODE_IDENT && !js_ast_fact_walk_skips_child(parent, node)) {
            auto* identifier = (AstIdentNode*)node;
            if (named(identifier->name, "this")) return false;
            // unknown host names can expose another reference to the global.
            if (!identifier_binding(p, identifier)) early_stores = false;
        }
        String* alias = global_self_alias_store(p, node);
        if (!alias) continue;
        for (AstNodeId j = 0; j < tree->count; j++) {
            AstNode* use = tree->nodes[j];
            AstNode* consumer = ast_index_parent(tree, use);
            String* name = use->node_type == AST_NODE_IDENT ? ((AstIdentNode*)use)->name :
                use->node_type == AST_NODE_MEMBER_EXPR || use->node_type == AST_NODE_INDEX_EXPR
                    ? member_spelling((AstFieldNode*)use) : NULL;
            if (!name || name->len != alias->len || memcmp(name->chars, alias->chars, name->len)) continue;
            if (use->node_type == AST_NODE_IDENT && consumer &&
                    js_ast_fact_walk_skips_child(consumer, use)) continue;
            if (!consumer || consumer->node_type != AST_NODE_ASSIGN ||
                    ((AstAssignNode*)consumer)->left != use || !global_self_alias_store(p, consumer)) return false;
        }
    }
    // before the first effect a fresh closed realm has no guest-installed
    // setter. Unread aliases cannot escape through later property callbacks;
    // direct/global-key escapes were already admitted by the source walk.
    if (early_stores && !p->dynamic_source && !p->execution_owner->shared_realm) return true;
    // reuse the existing whole-unit proof: computed keys cannot reach native
    // names or realm bindings, and reflection cannot mutate callable identities.
    plan_fixed_global_bindings(p);
    return p->global_mutations_closed;
}
static bool has_function_receiver_origin(MvpLmdProgram* p, AstNode* node, int depth = 0) {
    if (!node || depth == 16) return false;
    unsigned owner = kind(p, node);
    if (!(owner & K_FUNCTION)) return false;
    if (!(owner & ~(K_FUNCTION | K_NULL | K_UNDEFINED))) return true;
    if (node->node_type == AST_NODE_IDENT) {
        LmdBinding* binding = identifier_binding(p, (AstIdentNode*)node);
        return binding && has_function_receiver_origin(p, binding->initializer, depth + 1);
    }
    if (node->node_type == AST_NODE_CALL_EXPR) {
        auto* call = (AstCallNode*)node;
        if (call->callee->node_type != AST_NODE_MEMBER_EXPR &&
                call->callee->node_type != AST_NODE_INDEX_EXPR) return false;
        auto* method = (AstFieldNode*)call->callee;
        String* name = member_spelling(method);
        if (named(name, "bind")) return has_function_receiver_origin(p, method->object, depth + 1);
        LmdBinding* builtin = method->object->node_type == AST_NODE_IDENT
            ? identifier_binding(p, (AstIdentNode*)method->object) : NULL;
        int intrinsic = builtin ? builtin->intrinsic ? builtin->intrinsic : builtin->reflected_intrinsic : 0;
        // reflection and bind can return erased callable identities. An
        // ordinary call with an erased result supplies no such origin proof.
        if ((intrinsic == I_OBJECT || intrinsic == I_REFLECT) && named(name, "getPrototypeOf"))
            return has_function_receiver_origin(p, call->arguments, depth + 1);
        return intrinsic == I_REFLECT && named(name, "get");
    }
    if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) return false;
    String* name = member_spelling((AstFieldNode*)node);
    for (TypeId type : {LMD_TYPE_MAP, LMD_TYPE_ARRAY, LMD_TYPE_STRING})
        if (name && mvp_lmd_builtin_method(name, type)) return true;
    AstNode* object = ((AstFieldNode*)node)->object;
    for (int remaining = 16 - depth; remaining && object && object->node_type == AST_NODE_IDENT; remaining--) {
        LmdBinding* binding = identifier_binding(p, (AstIdentNode*)object);
        object = binding ? binding->initializer : NULL;
    }
    if (object && object->node_type == AST_NODE_ARRAY)
        for (AstNode* item = ((AstArrayNode*)object)->item; item; item = item->next)
            if (has_function_receiver_origin(p, item, depth + 1)) return true;
    // method values lose their callable kind in generic object projections.
    // Their source definitions still demonstrate a possible Function receiver.
    for (int i = 1; i < p->functions->length; i++) {
        AstNode* definition = (AstNode*)((LmdFunction*)p->functions->data[i])->ast;
        AstNode* parent = ast_index_parent(&p->frontend->ast_index, definition);
        String* key = NULL;
        if (definition->node_type == AST_NODE_METHOD) {
            auto* method = (AstMethodNode*)definition;
            key = property_spelling(method->key, method->computed);
        } else if (parent && parent->node_type == AST_NODE_PROPERTY &&
                ((AstPropertyNode*)parent)->value == definition) {
            auto* property = (AstPropertyNode*)parent;
            key = property_spelling(property->key, property->computed);
        } else if (parent && parent->node_type == AST_NODE_ASSIGN &&
                ((AstAssignNode*)parent)->right == definition) {
            AstNode* target = ((AstAssignNode*)parent)->left;
            if (target->node_type != AST_NODE_MEMBER_EXPR && target->node_type != AST_NODE_INDEX_EXPR) continue;
            key = member_spelling((AstFieldNode*)target);
        } else continue;
        if (!name || !key || (name->len == key->len && !memcmp(name->chars, key->chars, name->len))) return true;
    }
    return false;
}
static bool observes_function_constructor(MvpLmdProgram* p) {
    if (p->dynamic_source || !p->suspended_constructor_observed) return false;
    for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        AstNode* parent = ast_index_parent(&p->frontend->ast_index, node);
        AstNode* receiver = NULL;
        AstNode* key = NULL;
        String* name = NULL;
        bool pattern = node->node_type == AST_NODE_PROPERTY && parent &&
            parent->node_type == AST_NODE_MAP_PATTERN;
        if (pattern) {
            auto* property = (AstPropertyNode*)node;
            key = property->key;
            name = property_spelling(key, property->computed);
            AstNode* source = ast_index_parent(&p->frontend->ast_index, parent);
            if (source && source->node_type == AST_NODE_VARIABLE_DECLARATOR)
                receiver = ((AstDeclaratorNode*)source)->init;
            else if (source && (source->node_type == AST_NODE_ASSIGN || source->node_type == AST_NODE_ASSIGN_PATTERN))
                receiver = ((AstAssignNode*)source)->right;
        } else if (node->node_type == AST_NODE_MEMBER_EXPR || node->node_type == AST_NODE_INDEX_EXPR) {
            auto* member = (AstFieldNode*)node;
            receiver = member->object;
            key = member->property;
            name = member_spelling(member);
        } else continue;
        if (parent && parent->node_type == AST_NODE_ASSIGN &&
                ((AstAssignNode*)parent)->left == node && ((AstAssignNode*)parent)->op == OPERATOR_ASSIGN) continue;
        unsigned owner = receiver ? kind(p, receiver) : K_ANY;
        if (!(owner & K_FUNCTION)) continue;
        if (name) {
            if (named(name, "constructor")) {
                // reading constructor metadata does not invoke or expose the
                // constructor; mutations and escaped uses still admit source.
                if (parent && (parent->node_type == AST_NODE_MEMBER_EXPR ||
                        parent->node_type == AST_NODE_INDEX_EXPR) &&
                        ((AstFieldNode*)parent)->object == node &&
                        named(member_spelling((AstFieldNode*)parent), "name")) {
                    AstNode* consumer = ast_index_parent(&p->frontend->ast_index, parent);
                    bool write = consumer && ((consumer->node_type == AST_NODE_ASSIGN &&
                        ((AstAssignNode*)consumer)->left == parent) ||
                        consumer->node_type == AST_NODE_UNARY);
                    if (!write) continue;
                }
                return true;
            }
            continue;
        }
        // numeric indices cannot name the constructor. Unknown pattern sources
        // retain full semantics; ordinary dictionary projections keep their plans.
        if ((kind(p, key) & (K_STRING | K_OBJECT | K_ARRAY | K_MAP | K_FUNCTION | K_TYPED_ARRAY)) &&
                (pattern || has_function_receiver_origin(p, receiver)))
            return true;
    }
    return false;
}
static MvpLmdExecution* mvp_lmd_execute_owned(const char* source, size_t length, double* execution_ms,
        const MvpLmdHost* host, const MvpLmdOptions* options, Runtime* runtime) {
    if (execution_ms) *execution_ms = 0;
    MvpLmdExecution* e = runtime ? js_runtime_state.formal_mir_owner : NULL;
    bool existing = e != NULL;
    if (!e) e = (MvpLmdExecution*)mem_calloc(1, sizeof(MvpLmdExecution), MEM_CAT_EVAL);
    if (!e) return NULL;
    e->owner_context = runtime ? runtime_get_eval_context(runtime) : NULL;
    e->host_runtime = runtime;
    if (!existing) e->shared_realm = runtime && !(options && options->terminal_script);
    e->result = Item{.item = ITEM_ERROR};
    MvpLmdProgram* p = existing ? mvp_lmd_new_unit(e, &e->program) : &e->program;
    if (!p) return e;
    e->last_program = p;
    if (!existing) {
        if (host) { e->retained_host = *host; host = &e->retained_host; }
        e->host = host;
    } else host = e->host;
    if (existing && p->library) p->library->abort_kind = 0;
    bool native_harness = options && options->native_harness;
    bool module_source = options && options->module;
    for (;;) {
        p->execution_owner = e;
        p->host_enabled = host != NULL;
        p->typescript = options && options->typescript;
        // the public JS host exposes $262 like the retained interpreter; async
        // harness completion remains separately controlled by host->test262.
        p->test262_host = runtime || (host && host->test262);
        // public Runtime results may escape to host callbacks; retain their
        // program and receiver entry ABI even when the source has no method calls.
        p->receiver_abi = e->shared_realm;
        // install harness globals before Script declarations can reserve their names.
        p->script_bindings_pending = native_harness;
        // host entries are open Scripts: later calls share lexicals and may mutate
        // intrinsics. Standalone execution retains closed-unit analysis.
        p->module_realm = e->shared_realm || module_source ||
            (options && (options->preamble || native_harness));
        if (!source || !mvp_lmd_compile_unit(p, module_source ? "" : source,
                module_source ? 0 : length, 1, options ? options->filename : NULL)) return e;
        if (existing || e->shared_realm) break;
        bool open_alias = p->global_alias_store && !global_alias_stores_are_closed(p);
        if (!open_alias && !observes_function_constructor(p)) break;
        // receiver kinds are solved only after admission. Replan the uninstantiated
        // unit with full realm bindings before lowering or any guest side effect.
        mvp_lmd_release_unit(p);
        memset(p, 0, sizeof(*p));
        e->shared_realm = true;
    }
    if (options && options->cached_code) {
        p->relocations = arraylist_new(32);
        if (!p->relocations) return e;
        p->relocatable = true;
        p->cached_code = options->cached_code;
    }
    if (!mvp_lmd_compile_unit(p, NULL, 0, 2)) return e;
    p->cached_code = NULL;
    p->failure_phase = MVP_LMD_INTERNAL_FAILURE;
    if (context && context != e->owner_context) {
        mvp_lmd_program_diagnostic(p, NULL, "execution belongs to another evaluator thread"); return e;
    }
    lambda_stack_init();
    if (!runtime) {
        e->owned_runtime = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
        if (!e->owned_runtime) return e;
        runtime_init(e->owned_runtime);
        bool reusing_context = false;
        if (!js_prepare_eval_context(e->owned_runtime, true,
                &e->owner_context, &reusing_context, false)) return e;
    }
    // use the shared recoverable budget and unwind headroom for native entry guards.
    e->owner_context->stack_limit = lambda_stack_recoverable_limit();
    if (!eval_context_init(e->owner_context)) return e;
    if (!e->owner_context->heap) heap_init();
    if (!e->owner_context->heap) return e;
    e->owner_context->pool = e->owner_context->heap->pool;
    if ((runtime || p->host_active || p->promises || p->dynamic_source || native_harness) && (!js_runtime_state_init(e->owner_context) ||
            !js_runtime_state_ensure_input(e->owner_context))) return e;
    if ((runtime || p->global_reflection) && js_runtime_state_for(e->owner_context))
        js_runtime_state.formal_mir_owner = e;
    Item initialized = mvp_lmd_instantiate_unit(e, p, host);
    if (item_is_error(initialized)) { e->result = runtime_publish_result(e->owner_context, initialized); return e; }
    if (runtime) js_runtime_state.formal_mir_owner = e;
    if (native_harness) {
        // native closures capture the canonical global, including async completion state.
        if (!mvp_lmd_prepare_module_realm(p)) return e;
        initialized = js_test262_native_harness_install();
        if (item_is_error(initialized)) { e->result = runtime_publish_result(e->owner_context, initialized); return e; }
    }
    if (e->shared_realm || native_harness) {
        if (!module_source) {
            initialized = mvp_lmd_prepare_script_bindings(p);
            if (item_is_error(initialized)) { e->result = runtime_publish_result(e->owner_context, initialized); return e; }
        }
    }
    if (p->dynamic_source && !module_source) {
        initialized = mvp_lmd_publish_script_lexicals(p);
        if (item_is_error(initialized)) { e->result = runtime_publish_result(e->owner_context, initialized); return e; }
    }
    JsSourceModuleRecord* module = NULL;
    if (p->dynamic_source && !js_module_set_source_ops(&mvp_lmd_source_module_ops, mvp_lmd_program_realm(p))) return e;
    if (options && options->preamble) {
        // the harness is a separate Script: its directives cannot alter the
        // test's strictness, and its declarations share the realm environment.
        RootFrame roots(1);
        if (!roots.valid()) return e;
        String* text = heap_strcpy(options->preamble, options->preamble_length);
        if (!text) return e;
        Rooted<Item> harness(roots, Item{.item = s2it(text)});
        Item argument = harness.get();
        Item status = mvp_lmd_eval_script(context, p, &argument, 1, ItemNull, ItemNull, ItemNull);
        if (item_is_error(status)) { e->result = runtime_publish_result(e->owner_context, status); return e; }
    }
    if (module_source) {
        Runtime* runtime = mvp_lmd_prepare_module_realm(p);
        if (!runtime) return e;
        Item loaded = js_module_load_link(runtime, &mvp_lmd_source_module_ops, mvp_lmd_program_realm(p),
            options->filename ? options->filename : "[module]", source, length, &module);
        if (item_is_error(loaded)) { e->result = runtime_publish_result(e->owner_context, loaded); return e; }
    }
    // Module entry compiles an empty realm bootstrap before linking the
    // requested module. Dependencies must not replace its volume or its dump.
    MvpLmdProgram* measured = module && module->ops == &mvp_lmd_source_module_ops ?
        (MvpLmdProgram*)module->unit : p;
    bool report = measured && measured->frontend && measured->frontend->pass_timing.enabled;
    uint64_t started = execution_ms || report ? time_now_ns() : 0;
    p->failure_phase = MVP_LMD_RUNTIME_FAILURE;
    Item result = module ? js_module_evaluate(module) : mvp_lmd_enter_unit(p);
    if (module && !item_is_error(result)) result.item = ITEM_JS_UNDEFINED;
    if (execution_ms || report) {
        double elapsed_ms = time_elapsed_ms_f(started, time_now_ns());
        if (execution_ms) *execution_ms = elapsed_ms;
        if (report) js_publish_mir_execution_metrics(measured->frontend, measured->functions->length,
            (long)measured->finalized_instructions, (long)(elapsed_ms * 1000));
    }
    result = lambda_item_resolve_pending_slot(result);
    if (p->promises && !item_is_error(result) && !(options && options->nested_classic_script)) {
        // retain the source completion across jobs, including the shared flush budget's next batch.
        RootFrame roots(1);
        if (!roots.valid()) return e;
        uint64_t home = 0;
        Rooted<Item> completion(roots, lambda_item_adopt_scalar_home(result, &home));
        // waitAsync deadlines use the host loop without observable timer globals.
        Item status = p->timers || p->atomics
            ? js_event_loop_drain_result(true) : js_microtask_checkpoint_result();
        if (item_is_error(status)) completion.set(status);
        result = runtime_publish_result(e->owner_context, completion.get());
    }
    if (module && !item_is_error(result)) {
        if (module->status == JS_SOURCE_MODULE_FAILED) result = module->descriptor->evaluation_error;
        else if (module->status != JS_SOURCE_MODULE_EVALUATED) {
            LambdaError* error = err_create_heap(ERR_USER_ERROR, "module evaluation did not settle", NULL);
            result = error ? err2it(error) : ItemError;
        }
        else if (options->namespace_result) result = js_module_namespace_create(module);
    }
    if (p->library_runtime && p->library->abort_kind)
        result = mvp_lmd_fail(p->library->abort_kind - 1, p->library->abort_site);
    if (host && host->test262 && p->global_receiver && !item_is_error(result)) {
        // a script-defined setTimeout must not bypass host async completion.
        RootFrame completion_roots(1);
        if (!completion_roots.valid()) return e;
        uint64_t completion_home = 0;
        Rooted<Item> completion(completion_roots, lambda_item_adopt_scalar_home(result, &completion_home));
        Item global = p->slots[p->global_slot];
        const char required_key[] = "__lambda_test262_async_required";
        const char done_key[] = "__lambda_test262_async_done";
        // minimal scripts may never initialize the runtime name pool; these
        // host keys can share the program-owned canonical pool like MIR literals.
        String* required_name = name_pool_create_len(p->frontend->name_pool, required_key, sizeof(required_key) - 1);
        if (!required_name) return e;
        Item required = mvp_lmd_property_with_receiver(global, Item{.item = s2it(required_name)}, ItemNull, LMD_PROP_GET, global);
        if (item_is_error(required)) completion.set(required);
        else if (required.item == ITEM_TRUE) {
            String* done_name = name_pool_create_len(p->frontend->name_pool, done_key, sizeof(done_key) - 1);
            if (!done_name) return e;
            Item done = mvp_lmd_property_with_receiver(global, Item{.item = s2it(done_name)}, ItemNull, LMD_PROP_GET, global);
            if (item_is_error(done)) completion.set(done);
            else if (done.item != ITEM_TRUE) {
                LambdaError* error = err_create_heap(ERR_USER_ERROR, "async test did not call $DONE", NULL);
                completion.set(error ? err2it(error) : ItemError);
            }
        }
        e->result = runtime_publish_result(e->owner_context, completion.get());
        return e;
    }
    e->result = runtime_publish_result(e->owner_context, result);
    return e;
}
MvpLmdExecution* mvp_lmd_execute_with_options(const char* source, size_t length, double* execution_ms,
        const MvpLmdHost* host, const MvpLmdOptions* options) {
    return mvp_lmd_execute_owned(source, length, execution_ms, host, options, NULL);
}

Item mvp_lmd_execute_in_runtime(Runtime* runtime, const char* source, size_t length,
        const char* filename, uint64_t* result_home, JsParseMode mode, const MvpLmdCode* cached_code,
        bool namespace_result, bool native_harness) {
    if (!runtime) return ItemError;
    EvalContext* owner = runtime_get_eval_context(runtime);
    if (!owner || (context && context != owner)) return ItemError;
    bool reusing_context = false;
    // publish the same heap/name-pool tuple used by Runtime cleanup and reentry.
    if (!js_prepare_eval_context(runtime, true, &owner, &reusing_context, true) ||
            !js_runtime_state_ensure_input(owner)) return ItemError;
    // D8.4.2: the formal entry owns the same document binding formerly
    // performed after legacy MIR compilation, including stack-worker rebinding.
    if (runtime->dom_ui_context) dom_set_ui_context(runtime->dom_ui_context);
    if (runtime->dom_doc) dom_set_document(runtime->dom_doc);
    RuntimeExecutionScope execution_scope(owner);
    bool owns_turn = js_event_loop_begin_script_turn(execution_scope.is_outermost());
    // D6.3: Script retirement follows heap finalization; escaping closures and
    // nominal shapes keep their compiler-owned records throughout that lifetime.
    MvpLmdRetainedScript* retained = NULL;
    if (!js_runtime_state.formal_mir_owner) {
        retained = mvp_lmd_retain_execution(runtime);
        if (!retained) return ItemError;
    }
    MvpLmdHost host = {0, NULL, stdout};
    host.native_timers = true;
    host.argv = js_process_bootstrap_arguments(&host.argc);
    mode = js_resolve_parse_mode(source, length, mode);
    MvpLmdOptions options = {filename, (mode & JS_PARSE_MODULE) != 0};
    options.namespace_result = namespace_result;
    options.cached_code = cached_code;
    options.typescript = (mode & JS_PARSE_TYPESCRIPT) != 0;
    options.native_harness = native_harness;
    options.terminal_script = runtime->js_terminal_script;
    options.nested_classic_script = !options.module && !owns_turn;
    runtime->js_terminal_script = false;
    MvpLmdExecution* execution = mvp_lmd_execute_owned(source, length,
        &runtime->js_execution_ms, &host, &options, runtime);
    if (retained) retained->execution = execution;
    MvpLmdFailurePhase phase;
    const char* type = NULL;
    const char* message = mvp_lmd_diagnostic(execution, &phase, &type);
    Item result = mvp_lmd_result(execution);
    if (message && result.item == ITEM_ERROR && context && context->heap) {
        LambdaError* error = err_create_heap(phase == MVP_LMD_PARSE_FAILURE ? ERR_SYNTAX_ERROR :
            phase == MVP_LMD_ADMISSION_FAILURE ? ERR_NOT_IMPLEMENTED : ERR_USER_ERROR, message, NULL);
        result = error ? err2it(error) : ItemError;
    }
    if (message && item_is_error(result) && result.item != ITEM_ERROR) {
        RootFrame roots(1);
        Rooted<Item> failure(roots, result);
        LambdaError* error = it2err(failure.get());
        if (type) error->js_name_item = s2it(heap_create_name(type, strlen(type)));
        if (error->thrown_value_item && get_type_id(Item{.item = error->thrown_value_item}) == LMD_TYPE_MAP) {
            JsPropertyDescriptor descriptor = {};
            Item key = {.item = s2it(heap_create_name("message", 7))};
            Item found = mvp_lmd_get_own_property(Item{.item = error->thrown_value_item}, key, &descriptor);
            // reporting an uncaught value must not execute accessor code.
            if (!item_is_error(found) && found.item == ITEM_TRUE &&
                    (descriptor.flags & JS_PD_HAS_VALUE) && get_type_id(descriptor.value) == LMD_TYPE_STRING)
                error->js_message_item = descriptor.value.item;
        }
        result = failure.get();
    }
    if (message) log_error("js-mir: %s: %s", type ? type : "Error", message);
    return result_home ? lambda_item_adopt_scalar_home(result, result_home) : result;
}
MvpLmdExecution* mvp_lmd_execute(const char* source, size_t length, double* execution_ms,
        const MvpLmdHost* host) {
    return mvp_lmd_execute_with_options(source, length, execution_ms, host, NULL);
}
Item mvp_lmd_result(const MvpLmdExecution* e) { return e ? e->result : Item{.item = ITEM_ERROR}; }
const char* mvp_lmd_diagnostic(const MvpLmdExecution* e, MvpLmdFailurePhase* phase,
        const char** error_type) {
    if (!error_type) {
        const char* type = NULL;
        const char* message = mvp_lmd_diagnostic(e, phase, &type);
        if (e && type && message && strncmp(message, type, strlen(type))) {
            snprintf(e->result_diagnostic, sizeof(e->result_diagnostic), "%s: %s", type, message);
            return e->result_diagnostic;
        }
        return message;
    }
    const MvpLmdProgram* p = e ? (e->last_program ? e->last_program : &e->program) : NULL;
    if (phase) *phase = p ? p->failure_phase : MVP_LMD_INTERNAL_FAILURE;
    if (error_type) *error_type = p && p->failure_phase == MVP_LMD_PARSE_FAILURE ? "SyntaxError" : NULL;
    if (!e) return "MVP allocation failed";
    if (p->diagnostic[0]) return p->diagnostic;
    if (get_type_id(e->result) == LMD_TYPE_ERROR) {
        LambdaError* error = it2err(e->result);
        if (phase) *phase = p->failure_phase == MVP_LMD_RESOLUTION_FAILURE ? MVP_LMD_RESOLUTION_FAILURE :
            !error || error->code == ERR_POOL_EXHAUSTED ? MVP_LMD_INTERNAL_FAILURE :
            error->code == ERR_NOT_IMPLEMENTED ? MVP_LMD_ADMISSION_FAILURE : MVP_LMD_RUNTIME_FAILURE;
        if (error_type && error && !error->thrown_value_item) {
            *error_type = error->code == ERR_TYPE_MISMATCH ? "TypeError" :
                error->code == ERR_UNDEFINED_VARIABLE ? "ReferenceError" :
                error->code == ERR_INDEX_OUT_OF_BOUNDS ? "RangeError" :
                error->code == ERR_SYNTAX_ERROR ? "SyntaxError" : NULL;
        }
        if (error_type && error) {
            Item thrown = error->thrown_value_item
                ? Item{.item = error->thrown_value_item} : e->result;
            MvpLmdClass* cls = mvp_lmd_class_record(thrown);
            int kind = p->library && p->library->errors
                ? mvp_lmd_error_kind(cls ? &cls->nominal : NULL, p->library) : -1;
            if (kind >= 0) *error_type = mvp_lmd_error_names[kind];
            else {
                // shared native helpers return their Error carrier directly;
                // inspect its class metadata without running a guest name getter.
                JsClass native = js_error_class_id(thrown);
                if (native != JS_CLASS_NONE) *error_type = js_class_to_name(native);
            }
        }
        return error && error->message ? error->message : "MVP execution failed";
    }
    if (phase) *phase = MVP_LMD_SUCCESS;
    return NULL;
}
void mvp_lmd_dump(const MvpLmdExecution* e, FILE* output) {
    if (e && e->program.mir && output) MIR_output(e->program.mir, output);
}
Item mvp_lmd_compile_script_image(const char* source, size_t length,
        const char* filename, JsPreambleState* output) {
    if (!source || !output) return ItemError;
    // compile against a complete, uninstantiated realm. No guest values or
    // execution-owned metadata become part of the shared code image.
    MvpLmdProgram realm = {}, unit = {};
    realm.module_realm = realm.host_enabled = realm.test262_host = true;
    bool compiled = mvp_lmd_compile_unit(&realm, "", 0);
    if (compiled) {
        unit.realm_program = &realm;
        unit.library = realm.library;
        unit.module_realm = unit.host_enabled = unit.test262_host = unit.receiver_abi = true;
        unit.relocations = arraylist_new(32);
        unit.relocatable = true;
        compiled = unit.relocations && mvp_lmd_compile_unit(&unit, source, length, 2, filename);
    }
    if (compiled) {
        unit.code->source = mem_dup_n(source, length, MEM_CAT_EVAL);
        unit.code->source_length = length;
        unit.code->reference = mem_strdup(filename ? filename : "<script>", MEM_CAT_EVAL);
        compiled = unit.code->source && unit.code->reference;
    }
    if (compiled) {
        memset(output, 0, sizeof(*output));
        output->mvp_code = unit.code;
        mvp_lmd_code_retain(unit.code);
        output->mvp_realm = output->owns_compiled_state = true;
        output->mir_ctx = unit.code->mir;
        output->entry_func = unit.code->addresses->data[0];
        output->module_state_id = UINT32_MAX;
    } else {
        log_error("js-mvp-code-cache: compilation failed: %s", unit.diagnostic[0] ? unit.diagnostic : realm.diagnostic);
    }
    mvp_lmd_release_unit(&unit);
    mvp_lmd_release_unit(&realm);
    return compiled ? ItemNull : ItemError;
}
Item mvp_lmd_execute_script_image(Runtime* runtime, const MvpLmdCode* code) {
    if (!runtime || !code || !code->source) return ItemError;
    EvalContext* owner = runtime_get_eval_context(runtime);
    JsRuntimeState* state = owner ? js_runtime_state_for(owner) : NULL;
    if (!state || !state->formal_mir_owner) {
        // cached Scripts are children of a complete realm, including the
        // first preamble. Later entries share that same global environment.
        Item initialized = mvp_lmd_ensure_runtime_realm(runtime);
        if (item_is_error(initialized)) return initialized;
    }
    return mvp_lmd_execute_in_runtime(runtime, code->source, code->source_length,
        code->reference, NULL, JS_PARSE_SCRIPT, code);
}
// Source-derived naming and allocation plans are compiler facts; materialization is shared.
Item mvp_lmd_function_materialize_compiled(Item owner) {
    auto* callable = (MvpLmdCallable*)owner.function;
    MvpLmdProgram* p = callable->program;
    auto* ast = (AstFuncNode*)callable->def;
    int64_t prefix = 0;
    String* inferred = ast && !ast->name ? named_evaluation_spelling(p, (AstNode*)ast, &prefix) : NULL;
    LmdObjectPlan* layout = ast && p->function_construction ? object_plan(p, (AstNode*)ast, true) : NULL;
    return mvp_lmd_function_materialize(owner, inferred, prefix, layout ? layout->blueprint : NULL);
}
Item mvp_lmd_dynamic_import(MvpLmdProgram* program, Item specifier, const char* reference) {
    program = mvp_lmd_program_realm(program);
    MvpLmdRealmScope realm(program);
    return realm.complete(js_source_dynamic_import(specifier, reference, &mvp_lmd_source_module_ops, program));
}
