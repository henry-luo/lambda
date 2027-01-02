//==============================================================================
// Lambda Structured Error System Tests
//
// Tests the error handling infrastructure including:
// - Error code categories (1xx syntax, 2xx semantic, 3xx runtime, etc.)
// - Error message formatting
// - Stack trace capture
// - Negative test cases that verify proper error reporting
//==============================================================================

#include <gtest/gtest.h>
#include "test_lambda_compiler.hpp"
#include "../lambda/runtime/lambda-error.h"
#include "../lambda/runtime/recovery_frame.h"
#include "../lambda/runtime/ast_build.hpp"
#include "../lambda/runtime/mir_emitter_shared.hpp"
#include "../lambda/runtime/type_contract.hpp"
#include "../lambda/lambda-data.hpp"
#include "lambda/input/input.hpp"
#include "lambda/io/mark_builder.hpp"
#include "../lambda/validator/validator.hpp"
#include "../lambda/validator/validator_internal.hpp"
#include "lib/arraylist.h"
#include "lib/memtrack.h"
#include "lib/mempool.h"
#include "lib/shell.h"
#include "lib/file.h"
#include "lib/strbuf.h"
#include "test_eval_fixture.hpp"
#include <signal.h>
#include <stdlib.h>
#include <string>
#include <cstring>
#ifndef _WIN32
#include <unistd.h>
#endif

#ifdef _WIN32
#define LAMBDA_EXE "lambda.exe"
#else
#define LAMBDA_EXE "./lambda.exe"
#endif

//==============================================================================
// Type-contract metadata tests
//==============================================================================

TEST(LambdaAstMetadata, MixedResultInferencePreservesThePublicBoxedAbi) {
    const char* source =
        "type Node = {kind: string, value: int, child: Node?} | {kind: string, text: string, child: Node?}\n"
        "fn leaf() Node => {kind: \"leaf\", text: \"seven\", child: null}\n"
        "fn make(depth: int) Node => if (depth == 0) leaf() else {kind: \"branch\", value: 1, child: make(depth - 1)}\n"
        "fn choose(flag: bool) => if (flag) \"yes\" else false\n"
        "fn maybe(flag: bool) => if (flag) \"yes\";\n"
        "[choose(true), maybe(false)]\n";
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    Transpiler* tp = transpiler_create(pool);
    ASSERT_NE(tp, nullptr);
    AstNode* script = transpiler_build_ast(tp, source, "<ledger-inferred-results>");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(tp->runtime, nullptr);
    ASSERT_NE(tp->runtime->scripts, nullptr);
    AstIndex* index = &((Script*)tp->runtime->scripts->data[0])->ast_index;
    int checked = 0;
    for (uint32_t i = 0; i < index->function_count; i++) {
        AstFuncNode* function = (AstFuncNode*)index->functions[i].node;
        if (!function || !function->name) continue;
        TypeFunc* signature = (TypeFunc*)function->type;
        if (!strcmp(function->name->chars, "choose")) {
            EXPECT_EQ(signature->returned, &TYPE_ANY);
            EXPECT_TRUE(lambda_type_is_union(signature->inferred_return));
            EXPECT_FALSE(lambda_type_accepts_error(signature->inferred_return));
            checked++;
        } else if (!strcmp(function->name->chars, "maybe")) {
            EXPECT_EQ(signature->returned, &TYPE_ANY);
            EXPECT_NE(signature->inferred_return, &TYPE_ANY);
            EXPECT_TRUE(lambda_type_accepts_null(signature->inferred_return));
            checked++;
        }
    }
    EXPECT_EQ(checked, 2);
    transpiler_destroy(tp);
    pool_destroy(pool);
}

TEST_F(EvalContextTest, GenericJoinDoesNotMutateAnExistingStringBuffer) {
    RootFrame roots(4);
    Rooted<String*> first(roots, heap_strcpy("s", 1));
    Rooted<String*> second(roots, heap_strcpy("um", 2));
    Rooted<String*> original(roots, fn_strcat(first.get(), second.get()));
    ASSERT_NE(original.get(), nullptr);
    ASSERT_TRUE(original.get()->is_buffer);
    Rooted<Item> joined(roots, fn_join({.item = s2it(original.get())}, {.item = s2it(first.get())}));
    ASSERT_EQ(get_type_id(joined.get()), LMD_TYPE_STRING);
    EXPECT_EQ(original.get()->len, 3u);
    EXPECT_EQ(memcmp(original.get()->chars, "sum", 3), 0);
    String* result = joined.get().get_safe_string();
    ASSERT_NE(result, nullptr);
    EXPECT_EQ(result->len, 4u);
    EXPECT_EQ(memcmp(result->chars, "sums", 4), 0);
}

TEST_F(EvalContextTest, TypeMembershipSkipsReportsAndPreservesValidatorMode) {
    Item value = {.item = i2it(7)};
    TypeBinary choice = {};
    choice.type_id = LMD_TYPE_TYPE;
    choice.kind = TYPE_KIND_BINARY;
    choice.op = OPERATOR_UNION;
    choice.left = &TYPE_MAP;
    choice.right = &TYPE_ELMT;
    Item expected = {.type = (Type*)&choice};
    Pool* pool = eval.validator->get_pool();
    size_t before = 0, after = 0, reported = 0;
    pool_get_stats(pool, nullptr, &before);
    EXPECT_EQ(fn_is(value, expected), BOOL_FALSE);
    EXPECT_FALSE(eval.validator->is_fast_mode());
    pool_get_stats(pool, nullptr, &after);
    EXPECT_EQ(before, after);

    // explicit validation still builds a diagnosis; predicate calls should allocate less.
    ValidationResult* result = schema_validator_validate_type(eval.validator,
        value.to_const(), (Type*)&choice);
    ASSERT_NE(result, nullptr);
    EXPECT_FALSE(result->valid);
    EXPECT_GT(result->error_count, 0);
    pool_get_stats(pool, nullptr, &reported);
    EXPECT_LT(after - before, reported - after);

    eval.validator->set_fast_mode(true);
    EXPECT_EQ(fn_is(value, expected), BOOL_FALSE);
    EXPECT_TRUE(eval.validator->is_fast_mode());
    eval.validator->set_fast_mode(false);

    // generic kind checks have no structural walk and need no validator storage.
    pool_get_stats(pool, nullptr, &before);
    Type* kinds[] = {(Type*)&LIT_TYPE_MAP, (Type*)&LIT_TYPE_ELMT};
    for (Type* kind : kinds) EXPECT_EQ(fn_is(value, {.type = kind}), BOOL_FALSE);
    pool_get_stats(pool, nullptr, &after);
    EXPECT_EQ(before, after);

    // bare scalar arms and set operators use the same allocation-free verdict path.
    choice.left = &TYPE_INT;
    choice.right = &TYPE_STRING;
    pool_get_stats(pool, nullptr, &before);
    EXPECT_EQ(fn_is(value, expected), BOOL_TRUE);
    choice.op = OPERATOR_INTERSECT;
    EXPECT_EQ(fn_is(value, expected), BOOL_FALSE);
    choice.op = OPERATOR_EXCLUDE;
    EXPECT_EQ(fn_is(value, expected), BOOL_TRUE);
    pool_get_stats(pool, nullptr, &after);
    EXPECT_EQ(before, after);
}

TEST_F(EvalContextTest, DependentAdmissionDistinguishesErrorDataFromFailure) {
    // S11.4.3/S11.4.8v2: identical Item tags cannot report admission status.
    Item failure = ItemError;
    Bool admitted = BOOL_FALSE;
    Item result = lambda_type_check_env_status(failure, &TYPE_ANY, nullptr, "open", &admitted);
    EXPECT_EQ(result.item, failure.item);
    EXPECT_EQ(admitted, BOOL_TRUE);
    result = lambda_type_check_env_status(failure, &TYPE_INT, nullptr, "closed", &admitted);
    EXPECT_EQ(result.item, failure.item);
    EXPECT_EQ(admitted, BOOL_FALSE);

    TypeBinder* site = (TypeBinder*)alloc_type_kind(eval.pool, TYPE_KIND_BINDER, sizeof(TypeBinder));
    ASSERT_NE(site, nullptr);
    site->bound = &TYPE_ANY;
    // these selections are canonical static types, with no managed owner.
    Type* environment[1] = {};
    result = lambda_type_check_env_status(failure, (Type*)site, environment, "site", &admitted);
    EXPECT_EQ(result.item, failure.item);
    EXPECT_EQ(admitted, BOOL_TRUE);
    ASSERT_EQ(environment[0], &TYPE_ERROR);
    TypeBoundRef* reference = (TypeBoundRef*)alloc_type_kind(eval.pool, TYPE_KIND_BOUND_REF, sizeof(TypeBoundRef));
    ASSERT_NE(reference, nullptr);
    reference->bound = &TYPE_ANY;
    result = lambda_type_check_env_status(failure, (Type*)reference, environment, "reference", &admitted);
    EXPECT_EQ(result.item, failure.item);
    EXPECT_EQ(admitted, BOOL_TRUE);

    Item number = {.item = i2it(1)};
    result = lambda_type_check_env_status(number, (Type*)site, environment, "join", &admitted);
    EXPECT_EQ(get_type_id(result), LMD_TYPE_ERROR);
    EXPECT_EQ(admitted, BOOL_FALSE);
    EXPECT_EQ(environment[0], &TYPE_ERROR);
}

// S9.1.4v2/D5.3.2: closure environments, rather than native locals, own
// the shared binding after its parent's explicit root is released.
TEST_F(EvalContextTest, ConfinedCaptureHomesShareWritesAndTraceTheirValues) {
    RootFrame roots(5);
    const double initial = 1.000000000000001;
    const double replacement = 2.000000000000001;
    Rooted<Array*> home(roots, lambda_capture_home_new(push_d(initial)));
    ASSERT_NE(home.get(), nullptr);
    Rooted<void*> env(roots, heap_calloc_closure_env(16));
    ASSERT_NE(env.get(), nullptr);
    Rooted<Function*> first(roots, to_closure_named(nullptr, 0, env.get(), "first"));
    ASSERT_NE(first.get(), nullptr);
    first.get()->closure_field_count = 1;
    owned_item_slot_store((Item*)env.get(), 1, 0, Item{.array = home.get()});
    env.set(heap_calloc_closure_env(16));
    ASSERT_NE(env.get(), nullptr);
    Rooted<Function*> second(roots, to_closure_named(nullptr, 0, env.get(), "second"));
    ASSERT_NE(second.get(), nullptr);
    second.get()->closure_field_count = 1;
    owned_item_slot_store((Item*)env.get(), 1, 0, Item{.array = home.get()});
    home.set(nullptr);
    env.set(nullptr);
    heap_gc_collect();
    Array* first_home = ((Item*)first.get()->closure_env)[0].array;
    Array* second_home = ((Item*)second.get()->closure_env)[0].array;
    ASSERT_EQ(first_home, second_home);
    Rooted<Item> previous(roots, lambda_capture_home_read(first_home));
    lambda_capture_home_store(second_home, push_d(replacement));
    heap_gc_collect();
    EXPECT_DOUBLE_EQ(it2d(previous.get()), initial);
    EXPECT_DOUBLE_EQ(it2d(lambda_capture_home_read(
        ((Item*)first.get()->closure_env)[0].array)), replacement);
    // a newly stored managed value is reachable through either sibling only.
    Item text = {.item = s2it(heap_strcpy("capture survives", 16))};
    lambda_capture_home_store(((Item*)second.get()->closure_env)[0].array, text);
    heap_gc_collect();
    Item actual = lambda_capture_home_read(((Item*)first.get()->closure_env)[0].array);
    ASSERT_EQ(get_type_id(actual), LMD_TYPE_STRING);
    EXPECT_STREQ(actual.get_string()->chars, "capture survives");
}

TEST(MirRootGraphTest, SparsePredecessorsPreserveDenseTraversalOrder) {
    constexpr int blocks = 70, words = (blocks + 63) / 64;
    uint64_t successors[blocks * words] = {};
    for (int mode = 0; mode < 3; mode++) {
        memset(successors, 0, sizeof(successors));
        // empty graphs, loops and an indirect jump exercise the same edge contract.
        for (int from = 0; from < blocks; from++) for (int to = 0; to < blocks; to++) {
            bool edge = mode == 1 ? to == from || to == (from + 1) % blocks :
                mode == 2 && (from == 35 || (from * 17 + to * 13) % 37 == 0);
            if (edge) successors[from * words + to / 64] |= UINT64_C(1) << (to % 64);
        }
        MirRootPredecessors graph = em_root_build_predecessors(successors, blocks, words);
        ASSERT_NE(graph.offsets, nullptr);
        int position = 0;
        for (int to = 0; to < blocks; to++) {
            EXPECT_EQ(graph.offsets[to], position);
            for (int from = 0; from < blocks; from++) {
                if (!(successors[from * words + to / 64] & (UINT64_C(1) << (to % 64)))) continue;
                ASSERT_NE(graph.edges, nullptr);
                EXPECT_EQ(graph.edges[position++], from);
            }
            EXPECT_EQ(graph.offsets[to + 1], position);
        }
        em_root_free_predecessors(&graph);
        EXPECT_EQ(graph.offsets, nullptr);
        EXPECT_EQ(graph.edges, nullptr);
    }
}

TEST(ValueRepresentationTest, CanonicalRepUsesTheFullSemanticContract) {
    EXPECT_EQ(lambda_canonical_rep(&TYPE_INT), VALUE_REP_INT_LANE);
    EXPECT_EQ(lambda_canonical_rep(&TYPE_FLOAT), VALUE_REP_F64);
    EXPECT_EQ(lambda_canonical_rep(&TYPE_BOOL), VALUE_REP_I64);
    EXPECT_EQ(lambda_canonical_rep(&TYPE_INT64), VALUE_REP_I64);
    EXPECT_EQ(lambda_canonical_rep(&TYPE_UINT64), VALUE_REP_U64);
    EXPECT_EQ(lambda_canonical_rep(&TYPE_STRING), VALUE_REP_RAW_GC_POINTER);
    EXPECT_EQ(lambda_canonical_rep(&TYPE_TYPE), VALUE_REP_RAW_NON_GC_POINTER);
    EXPECT_EQ(lambda_canonical_rep(&TYPE_ANY), VALUE_REP_ITEM);
    EXPECT_EQ(lambda_canonical_rep(&TYPE_INTEGER), VALUE_REP_ITEM);
    EXPECT_EQ(lambda_canonical_rep(&TYPE_NUMBER), VALUE_REP_ITEM);
    EXPECT_EQ(lambda_canonical_rep_for_type_id(LMD_TYPE_INT),
        VALUE_REP_INT_LANE);
    EXPECT_EQ(lambda_canonical_rep_for_type_id(LMD_TYPE_INT64),
        VALUE_REP_I64);
    EXPECT_EQ(lambda_canonical_rep_for_type_id(LMD_TYPE_ARRAY_NUM),
        VALUE_REP_RAW_GC_POINTER);

    TypeConstrained constrained = {};
    constrained.type_id = LMD_TYPE_TYPE;
    constrained.kind = TYPE_KIND_CONSTRAINED;
    constrained.base = &TYPE_FLOAT;
    EXPECT_EQ(lambda_canonical_rep((Type*)&constrained), VALUE_REP_F64);

    TypeParam parameter = {};
    parameter.type_id = LMD_TYPE_TYPE;
    parameter.kind = TYPE_KIND_PARAM;
    parameter.full_type = &TYPE_INT;
    EXPECT_EQ(lambda_canonical_rep((Type*)&parameter), VALUE_REP_INT_LANE);

    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    Type* nullable_int = lambda_type_nullable_normalized(pool, &TYPE_INT);
    Type* int_or_string = lambda_type_union_normalized(pool, &TYPE_INT,
        &TYPE_STRING);
    ASSERT_NE(nullable_int, nullptr);
    ASSERT_NE(int_or_string, nullptr);
    EXPECT_EQ(lambda_canonical_rep(nullable_int), VALUE_REP_INT_LANE);
    EXPECT_EQ(lambda_canonical_rep(int_or_string), VALUE_REP_ITEM);
    Type* nullable_int64 = lambda_type_nullable_normalized(pool, &TYPE_INT64);
    ASSERT_NE(nullable_int64, nullptr);
    EXPECT_EQ(lambda_canonical_rep(nullable_int64), VALUE_REP_ITEM);
    pool_destroy(pool);
}

TEST(ValueRepresentationTest, NullableWideArraysUseDestinationOwnedTypedItems) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);

    Type* contracts[] = {
        lambda_type_nullable_normalized(pool, &TYPE_INT64),
        lambda_type_nullable_normalized(pool, &TYPE_UINT64),
    };
    for (Type* contract : contracts) {
        LaneStorageDesc scalar = lambda_lane_storage_desc_for(contract);
        EXPECT_EQ((int)scalar.kind, (int)LANE_STORAGE_ITEM);

        LaneStorageDesc array = {};
        ASSERT_TRUE(lambda_type_array_lane_storage_desc(contract, &array));
        EXPECT_EQ((int)array.kind, (int)LANE_STORAGE_TYPED_ITEM);
        EXPECT_EQ((int)array.byte_size, (int)sizeof(TypedItem));
        EXPECT_EQ((int)array.nullable, 1);
        EXPECT_EQ((int)array.native, 1);

        ShapeEntry map_field = {};
        shape_entry_set_type(&map_field, contract);
        const LaneStorageDesc* map = shape_entry_storage(&map_field);
        EXPECT_EQ((int)map->kind, (int)LANE_STORAGE_TYPED_ITEM);
        EXPECT_EQ((int)map->byte_size, (int)sizeof(TypedItem));
        EXPECT_EQ((int)map->nullable, 1);
        EXPECT_EQ((int)map->native, 1);

        Array storage = {};
        storage.type_id = LMD_TYPE_ARRAY;
        array_native_lane_configure(&storage, &array);
        EXPECT_TRUE(array_native_lane_matches_desc(&storage, &array));
    }

    pool_destroy(pool);
}

static TypeUnary array_contract_for_test(Type* element) {
    TypeUnary type = {};
    type.type_id = LMD_TYPE_TYPE;
    type.kind = TYPE_KIND_UNARY;
    type.op = OPERATOR_ARRAY;
    type.operand = element;
    return type;
}

TEST(ValueRepresentationTest, ArrayCertificateIdentityStillChecksTheLiveCarrier) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    Type* elements[] = {&TYPE_INT, &TYPE_BOOL, &TYPE_FLOAT};
    ArrayNumElemType lanes[] = {ELEM_INT, ELEM_BOOL, ELEM_FLOAT64};
    for (int i = 0; i < 3; i++) {
        TypeUnary contract = array_contract_for_test(elements[i]);
        TypeUnary equivalent = array_contract_for_test(elements[i]);
        TypeUnary nested = array_contract_for_test((Type*)&contract);
        ArrayRepCert* cert = lambda_array_rep_cert_create(pool, (Type*)&contract);
        ASSERT_NE(cert, nullptr);
        EXPECT_TRUE(cert->has_array_num_lane);
        EXPECT_EQ(cert->array_num_elem, lanes[i]);
        ArrayNum array = {};
        array.type_id = LMD_TYPE_ARRAY_NUM;
        array.set_elem_type(lanes[i]);
        Item value = {.array_num = &array};
        // D5.1.2, D8.5.1: a unit-owned vector can outlive the admitting heap.
        array.is_static = array.is_immortal = 1;
        lambda_array_install_rep_cert(value, cert);
        EXPECT_EQ(array.rep_cert, nullptr);
        array.is_static = array.is_immortal = 0;
        lambda_array_install_rep_cert(value, cert);
        EXPECT_TRUE(lambda_array_rep_proves_cert(value, cert, true));
        EXPECT_TRUE(lambda_array_rep_proves(value, (Type*)&equivalent, true));
        EXPECT_FALSE(lambda_array_rep_proves(value, (Type*)&nested, true));
        array.set_elem_type(lanes[(i + 1) % 3]);
        EXPECT_FALSE(lambda_array_rep_proves_cert(value, cert, true));
        EXPECT_FALSE(lambda_array_rep_proves(value, (Type*)&contract, true));
        array.set_elem_type(lanes[i]);
        lambda_array_clear_rep_cert(value);
        EXPECT_FALSE(lambda_array_rep_proves_cert(value, cert, true));
    }
    EXPECT_FALSE(lambda_array_contract_compatible(&TYPE_INT, &TYPE_INT, true));
    pool_destroy(pool);
}

TEST(ValueRepresentationTest, OwnedNumericTensorProvesNestedPrimitiveContract) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    TypeUnary row = array_contract_for_test(&TYPE_INT);
    TypeUnary matrix = array_contract_for_test((Type*)&row);
    ArrayRepCert* cert = lambda_array_rep_cert_create(pool, (Type*)&matrix);
    ASSERT_NE(cert, nullptr);
    EXPECT_EQ(cert->rank, 2);
    EXPECT_TRUE(cert->has_array_num_lane);
    EXPECT_EQ(cert->array_num_elem, ELEM_INT);

    alignas(ArrayNumShape) uint8_t shape_storage[
        sizeof(ArrayNumShape) + 4 * sizeof(int64_t)] = {};
    ArrayNumShape* shape = (ArrayNumShape*)shape_storage;
    shape->ndim = 2;
    shape->backing_kind = ARRAY_NUM_BACKING_GC_OWNED;

    ArrayNum array = {};
    array.type_id = LMD_TYPE_ARRAY_NUM;
    array.set_elem_type(ELEM_INT);
    array.is_ndim = 1;
    array.extra = (int64_t)(uintptr_t)shape;
    array.rep_cert = cert;
    Item value = {.array_num = &array};
    EXPECT_TRUE(lambda_array_num_representation_proves_primitive_contract(
        value, (Type*)&matrix));
    EXPECT_TRUE(lambda_array_rep_proves_cert(value, cert, true));

    shape->ndim = 3;
    EXPECT_FALSE(lambda_array_num_representation_proves_primitive_contract(
        value, (Type*)&matrix));
    EXPECT_FALSE(lambda_array_rep_proves_cert(value, cert, true));
    shape->ndim = 2;
    array.is_view = 1;
    EXPECT_FALSE(lambda_array_num_representation_proves_primitive_contract(
        value, (Type*)&matrix));
    EXPECT_FALSE(lambda_array_rep_proves_cert(value, cert, true));
    array.is_view = 0;
    array.set_elem_type(ELEM_FLOAT64);
    EXPECT_FALSE(lambda_array_num_representation_proves_primitive_contract(
        value, (Type*)&matrix));
    EXPECT_FALSE(lambda_array_rep_proves_cert(value, cert, true));
    pool_destroy(pool);
}

TEST(ValueRepresentationTest, ArrayCertificateKeepsNullablePointerStorageDistinct) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    TypeUnary strings = array_contract_for_test(&TYPE_STRING);
    Type* nullable = lambda_type_nullable_normalized(pool, &TYPE_STRING);
    TypeUnary optionals = array_contract_for_test(nullable);
    ArrayRepCert* cert = lambda_array_rep_cert_create(pool, (Type*)&strings);
    ASSERT_NE(cert, nullptr);
    EXPECT_FALSE(cert->has_array_num_lane);
    Array array = {};
    array.type_id = LMD_TYPE_ARRAY;
    array.rep_cert = cert;
    Item value = {.array = &array};
    // A certificate on boxed slots never authorizes native String* loads.
    EXPECT_FALSE(lambda_array_rep_proves_cert(value, cert, true));
    array_native_lane_configure(&array, &cert->leaf_lane);
    EXPECT_TRUE(lambda_array_rep_proves_cert(value, cert, true));
    EXPECT_FALSE(lambda_array_rep_proves(value, (Type*)&optionals, true));
    LaneStorageDesc optional_lane = lambda_lane_storage_desc_for(nullable);
    array_native_lane_configure(&array, &optional_lane);
    EXPECT_FALSE(lambda_array_rep_proves_cert(value, cert, true));
    pool_destroy(pool);
}

TEST(ValueRepresentationTest, DirectTransitionsKeepLogicalAndPhysicalAxesSeparate) {
    EXPECT_NE(VALUE_REP_INT_LANE, VALUE_REP_I64);
    EXPECT_NE(VALUE_REP_INT_LANE, VALUE_REP_MACHINE_I64);
    EXPECT_EQ(em_mir_type_for_rep(VALUE_REP_ITEM), MIR_T_I64);
    EXPECT_EQ(em_mir_type_for_rep(VALUE_REP_INT_LANE), MIR_T_I64);
    EXPECT_EQ(em_mir_type_for_rep(VALUE_REP_I64), MIR_T_I64);
    EXPECT_EQ(em_mir_type_for_rep(VALUE_REP_F64), MIR_T_D);

    MirEmitter emitter = {};
    MirValue lane = em_value(1, MIR_T_I64, LMD_TYPE_INT,
        VALUE_REP_INT_LANE, JIT_VALUE_NON_GC_SCALAR, &TYPE_INT);
    MirValue same = em_require_rep(&emitter, lane, VALUE_REP_INT_LANE);
    EXPECT_EQ(same.reg, lane.reg);
    EXPECT_EQ(same.rep, VALUE_REP_INT_LANE);
    EXPECT_EQ(same.semantic_contract, &TYPE_INT);
}

TEST(ValueRepresentationTest, UnsupportedDirectTransitionFailsClosed) {
    MirEmitter emitter = {};
    MirValue lane = em_value(1, MIR_T_I64, LMD_TYPE_INT,
        VALUE_REP_INT_LANE, JIT_VALUE_NON_GC_SCALAR, &TYPE_INT);
#ifdef __APPLE__
    // Verify D2.3.5 at SIGABRT delivery. Darwin can stall while reaping a crash.
    EXPECT_EXIT({
        if (signal(SIGABRT, [](int received) { _Exit(received); }) == SIG_ERR) {
            _Exit(EXIT_FAILURE);
        }
        em_require_rep(&emitter, lane, VALUE_REP_MACHINE_I64);
    }, ::testing::ExitedWithCode(SIGABRT), "");
#else
    EXPECT_DEATH(em_require_rep(&emitter, lane, VALUE_REP_MACHINE_I64), "");
#endif
}

TEST(TypeContractMetadataTest, InternalTopExclusionsStayDistinctFromAny) {
    EXPECT_TRUE(lambda_type_accepts_error(&TYPE_ANY));
    EXPECT_TRUE(lambda_type_accepts_null(&TYPE_ANY));

    EXPECT_FALSE(lambda_type_accepts_error(&TYPE_ANY_NO_ERROR));
    EXPECT_TRUE(lambda_type_accepts_null(&TYPE_ANY_NO_ERROR));
    EXPECT_TRUE(lambda_type_accepts_error(&TYPE_ANY_NO_NULL));
    EXPECT_FALSE(lambda_type_accepts_null(&TYPE_ANY_NO_NULL));
    EXPECT_FALSE(lambda_type_accepts_error(&TYPE_ANY_NO_ERROR_OR_NULL));
    EXPECT_FALSE(lambda_type_accepts_null(&TYPE_ANY_NO_ERROR_OR_NULL));

    EXPECT_STREQ(type_contract_display_name(&TYPE_ANY_NO_ERROR), "any \\ error");
    EXPECT_STREQ(type_contract_display_name(&TYPE_ANY_NO_ERROR_OR_NULL),
        "any \\ {error, null}");
}

TEST(TypeContractMetadataTest, ConstrainedErrorChannelsFollowTheirBase) {
    TypeConstrained constrained = {};
    constrained.type_id = LMD_TYPE_TYPE;
    constrained.kind = TYPE_KIND_CONSTRAINED;
    constrained.base = &TYPE_ERROR;
    EXPECT_TRUE(lambda_type_accepts_error((Type*)&constrained));

    TypeConstrained nested = constrained;
    nested.base = (Type*)&constrained;
    EXPECT_TRUE(lambda_type_accepts_error((Type*)&nested));

    TypeUnary optional = {};
    optional.type_id = LMD_TYPE_TYPE;
    optional.kind = TYPE_KIND_UNARY;
    optional.op = OPERATOR_OPTIONAL;
    optional.operand = (Type*)&nested;
    TypeBinary choice = {};
    choice.type_id = LMD_TYPE_TYPE;
    choice.kind = TYPE_KIND_BINARY;
    choice.op = OPERATOR_UNION;
    choice.left = &TYPE_INT;
    choice.right = (Type*)&nested;
    EXPECT_TRUE(lambda_type_accepts_error((Type*)&optional));
    EXPECT_TRUE(lambda_type_accepts_error((Type*)&choice));
    EXPECT_FALSE(lambda_type_accepts_null((Type*)&nested));
    EXPECT_TRUE(lambda_type_accepts_null((Type*)&optional));
    EXPECT_FALSE(lambda_type_accepts_null((Type*)&choice));
    EXPECT_TRUE(lambda_type_contract_is_subtype((Type*)&nested, &TYPE_ERROR));
    EXPECT_FALSE(lambda_type_contract_is_subtype(&TYPE_ERROR, (Type*)&nested));
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    EXPECT_EQ(lambda_type_normal_admission_contract(pool, (Type*)&choice), &TYPE_INT);

    TypeUnary nullable_error = optional;
    nullable_error.operand = &TYPE_ERROR;
    TypeConstrained maybe_error = constrained;
    maybe_error.base = (Type*)&nullable_error;
    TypeConstrained nested_maybe = constrained;
    nested_maybe.base = (Type*)&maybe_error;
    EXPECT_TRUE(lambda_type_accepts_error((Type*)&nested_maybe));
    EXPECT_TRUE(lambda_type_accepts_null((Type*)&nested_maybe));
    TypeBinary nullable_choice = choice;
    nullable_choice.left = &TYPE_FLOAT;
    nullable_choice.right = (Type*)&maybe_error;
    Type* normal = lambda_type_normal_admission_contract(pool, (Type*)&nullable_choice);
    ASSERT_NE(normal, nullptr);
    EXPECT_TRUE(lambda_type_contract_is_subtype(&TYPE_FLOAT, normal));
    EXPECT_TRUE(lambda_type_accepts_null(normal));
    EXPECT_FALSE(lambda_type_accepts_error(normal));
    pool_destroy(pool);

    constrained.base = &TYPE_INT;
    EXPECT_FALSE(lambda_type_accepts_error((Type*)&nested));
    EXPECT_FALSE(lambda_type_accepts_error((Type*)&optional));
    EXPECT_FALSE(lambda_type_accepts_error((Type*)&choice));
    EXPECT_FALSE(lambda_type_accepts_null((Type*)&nested));
    EXPECT_TRUE(lambda_type_accepts_null((Type*)&optional));
    maybe_error.base = &TYPE_ANY_NO_ERROR_OR_NULL;
    EXPECT_FALSE(lambda_type_accepts_error((Type*)&nested_maybe));
    EXPECT_FALSE(lambda_type_accepts_null((Type*)&nested_maybe));
}

TEST(TypeContractMetadataTest, MapStorageDoesNotEstablishNominalIdentity) {
    TypeNominal record = {};
    TypeNominal foreign = {};
    TypeNominal derived = {};
    derived.base = &record;
    TypeMap structural = {};
    structural.type_id = LMD_TYPE_MAP;
    TypeMap nominal = structural;
    nominal.is_nominal = true;
    nominal.is_trusted_contract = true;
    nominal.nominal = &record;
    TypeMap unrelated = nominal;
    unrelated.nominal = &foreign;
    TypeMap subtype = nominal;
    subtype.nominal = &derived;

    // S11.3.1v2: identical field bytes cannot replace record identity or inheritance.
    EXPECT_EQ(lambda_map_contract_relation(&structural, &nominal), MAP_CONTRACT_INCOMPATIBLE);
    EXPECT_EQ(lambda_map_contract_relation(&unrelated, &nominal), MAP_CONTRACT_INCOMPATIBLE);
    EXPECT_EQ(lambda_map_contract_relation(&subtype, &nominal), MAP_CONTRACT_STORAGE_COMPATIBLE);
    EXPECT_EQ(lambda_map_contract_relation(&nominal, &nominal), MAP_CONTRACT_EXACT_TRUSTED);
    EXPECT_EQ(lambda_map_contract_relation(&nominal, &structural), MAP_CONTRACT_STORAGE_COMPATIBLE);
    AstMapNode literal = {};
    EXPECT_FALSE(ast_map_literal_keys_follow_contract(&literal, &nominal));
    EXPECT_TRUE(ast_map_literal_keys_follow_contract(&literal, &structural));
}

TEST(TypeContractMetadataTest, RemovesAndNormalizesErrorAndNullConstituents) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);

    Type* int_or_error = lambda_type_union_normalized(pool, &TYPE_INT, &TYPE_ERROR);
    ASSERT_NE(int_or_error, nullptr);
    EXPECT_TRUE(lambda_type_has_proven_error(int_or_error));
    EXPECT_EQ(lambda_type_remove_error(pool, int_or_error), &TYPE_INT);

    Type* int_or_null = lambda_type_union_normalized(pool, &TYPE_INT, &TYPE_NULL);
    ASSERT_NE(int_or_null, nullptr);
    EXPECT_EQ(lambda_type_remove_error_and_null(pool, int_or_null), &TYPE_INT);

    EXPECT_EQ(lambda_type_remove_error(pool, &TYPE_ANY), &TYPE_ANY_NO_ERROR);
    EXPECT_EQ(lambda_type_remove_error_and_null(pool, &TYPE_ANY),
        &TYPE_ANY_NO_ERROR_OR_NULL);
    EXPECT_EQ(lambda_type_union_normalized(pool, &TYPE_ANY_NO_ERROR, &TYPE_ERROR),
        &TYPE_ANY);

    pool_destroy(pool);
}

TEST(TypeContractMetadataTest, ComparisonChecksCompactContainerDescriptorsSafely) {
    // Generic container descriptors have no nested/shape payload (D4.3.3).
    Type* types[] = {&TYPE_ARRAY, &TYPE_LIST, &TYPE_MAP, &TYPE_OBJECT, &TYPE_ELMT};
    for (Type* type : types) {
        EXPECT_FALSE(lambda_type_comparison_may_error(type, true, false));
        EXPECT_TRUE(lambda_type_comparison_may_error(type, true, true));
        EXPECT_FALSE(lambda_type_comparison_may_error(type, false, true));
    }
}

TEST(TypeContractMetadataTest, OrNarrowingRetainsErrorInTheInternalTop) {
    const char* args[] = {LAMBDA_EXE, "--emit-ast-dump",
        "test/lambda/type_or_narrowing.ls", NULL};
    ShellOptions options = {0};
    options.timeout_ms = 10000;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);

    ASSERT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
    ASSERT_NE(result.stdout_buf, nullptr);
    // S7.5.3v2: an explicit-any source loses null, while errors remain possible.
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_BINARY <op \"or\"> <value_type \"any \\\\ null\">"),
        nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_BINARY <op \"or\"> <value_type \"int\">"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_CALL_EXPR <value_type \"type\"> <value_may_error true>"),
        nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_BINARY <op \"or\"> <value_type \"type\"> <value_may_error false>"),
        nullptr);

    shell_result_free(&result);
}

TEST(TypeContractMetadataTest, AstDumpPreservesSignatureAndEffectMetadata) {
    const char* args[] = {LAMBDA_EXE, "--emit-ast-dump",
        "test/lambda/type_contract_metadata.ls", NULL};
    ShellOptions options = {0};
    options.timeout_ms = 10000;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);

    ASSERT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
    ASSERT_NE(result.stdout_buf, nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_FUNC <name \"forward\"> <return_contract \"any \\\\ error\"> "
        "<return_contract_explicit false>"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_PARAM <name \"value\"> <contract \"any \\\\ error\"> "
        "<contract_explicit false>"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_FUNC <name \"explicit\"> <return_contract \"any\"> "
        "<return_contract_explicit true>"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_PARAM <name \"value\"> <contract \"any\"> "
        "<contract_explicit true>"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_FUNC_EXPR <return_contract \"any \\\\ error\"> "
        "<return_contract_explicit false>"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_FUNC <name \"precise\"> <return_contract \"any \\\\ error\"> "
        "<return_contract_explicit false> <effective_return \"int\">"), nullptr);
    // An unannotated procedure can propagate its unannotated parameter's
    // error effect even though its declared return contract remains `any`.
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_PROC <name \"procedural\"> <return_contract \"any\"> "
        "<return_contract_explicit false> <effective_return \"any \\\\ error\">"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_SYS_FUNC <name \"int\"> <success_type \"int\"> "
        "<may_return_error true>"), nullptr);

    shell_result_free(&result);

    const char* import_args[] = {LAMBDA_EXE, "--emit-ast-dump",
        "test/lambda/type_contract_metadata_import.ls", NULL};
    result = lambda_test_shell_exec(LAMBDA_EXE, import_args, &options);
    ASSERT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
    ASSERT_NE(result.stdout_buf, nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_IDENT <name \"imported\"> <function_return_contract \"any \\\\ error\"> "
        "<function_return_contract_explicit false> <function_effective_return \"any \\\\ error\">"),
        nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_IDENT <name \"imported_precise\"> "
        "<function_return_contract \"any \\\\ error\"> "
        "<function_return_contract_explicit false> <function_effective_return \"int\">"),
        nullptr);
    shell_result_free(&result);
}

TEST(TypeContractMetadataTest, AstDumpViewStateBindingsCarryNoParameterContract) {
    // A view `state` binding is an AST_NODE_PARAM whose TypeParam carries no
    // contract. It once held its initializer's plain Type, and dumping a
    // handler's assignment to it read a contract past the end of that Type.
    const char* args[] = {LAMBDA_EXE, "--emit-ast-dump",
        "test/lambda/view_state.ls", NULL};
    ShellOptions options = {0};
    options.timeout_ms = 10000;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);

    ASSERT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
    ASSERT_NE(result.stdout_buf, nullptr);
    // the census trailer follows the tree, so the whole dump was emitted
    EXPECT_NE(strstr(result.stdout_buf, "<any_census "), nullptr);
    EXPECT_NE(strstr(result.stdout_buf, "<AST_NODE_PARAM <name \"flag\">>>"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf, "<AST_NODE_PARAM <name \"cursor\">>>"), nullptr);
    // f16 initializers: the width NUM_FLOAT16 equals TYPE_KIND_PARAM, so a
    // plain Type here was taken for a TypeParam and still crashed
    EXPECT_NE(strstr(result.stdout_buf, "<AST_NODE_PARAM <name \"level\">>>"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf, "<AST_NODE_PARAM <name \"trim\">>>"), nullptr);
    // a handler's own parameter is still a TypeParam with its contract
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_PARAM <name \"e\"> <contract \"any \\\\ error\"> "
        "<contract_explicit false>>"), nullptr);

    shell_result_free(&result);
}

TEST(TypeContractMetadataTest, SysFuncRelationsInstantiateSelectedArguments) {
    const char* args[] = {LAMBDA_EXE, "--emit-ast-dump",
        "test/lambda/sysfunc_type_relations.ls", NULL};
    ShellOptions options = {0};
    options.timeout_ms = 10000;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);

    ASSERT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
    ASSERT_NE(result.stdout_buf, nullptr);
    // S11.4.9/D4.3.4: fill binds from argument 1, and its collection/text
    // consumers retain that relation rather than falling back to `any`.
    EXPECT_NE(strstr(result.stdout_buf,
        "<value_type_element_type \"int\">"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<value_type_element_type \"string\">"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_SYS_FUNC <name \"fill\">"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_CALL_EXPR <value_type \"any\"> <value_may_error true>\n"
        "                <function\n"
        "                  <AST_NODE_SYS_FUNC <name \"fill\">"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_SYS_FUNC <name \"slice\">"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_SYS_FUNC <name \"sort\">"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_CALL_EXPR <value_type \"array\"> <value_may_error false>\n"
        "                    <function\n"
        "                      <AST_NODE_SYS_FUNC <name \"take\">"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_CALL_EXPR <value_type \"string\"> <value_may_error false>\n"
        "                    <function\n"
        "                      <AST_NODE_SYS_FUNC <name \"replace\">"), nullptr);

    shell_result_free(&result);
}

TEST(TypeBinderTest, AstDumpPreservesBinderSitesAndDependentReferences) {
    const char* args[] = {LAMBDA_EXE, "--emit-ast-dump",
        "test/lambda/type_binder.ls", NULL};
    ShellOptions options = {0};
    options.timeout_ms = 10000;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);

    ASSERT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
    ASSERT_NE(result.stdout_buf, nullptr);
    // S11.4.8/D4.1.1: slots make binder sites and dependent uses distinct.
    EXPECT_NE(strstr(result.stdout_buf,
        "<TypeBinder <name \"U\"> <slot 0> <bound \"number\">>"), nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "<TypeBoundRef <slot 0> <bound \"number\">>"), nullptr);

    shell_result_free(&result);
}

TEST(TypeInferenceStructuralTest, IP1OperatorsPublishPreciseTypes) {
    // IP1 [Type_Infer TIG5/TIG6/TIG11/TIG12/TIG16]: operators that previously
    // fell back to `any` now publish the type their operands prove.
    const char* args[] = {LAMBDA_EXE, "--emit-ast-dump",
        "test/lambda/type_infer_ip1.ls", NULL};
    ShellOptions options = {0};
    options.timeout_ms = 10000;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    ASSERT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
    ASSERT_NE(result.stdout_buf, nullptr);

    // TIG5: `and` over two bools is bool, not any; over mixed operands it is
    // their union (a union renders under the shared `type` tag).
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_BINARY <op \"and\"> <value_type \"bool\">"), nullptr)
        << result.stdout_buf;
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_BINARY <op \"and\"> <value_type \"type\">"), nullptr)
        << result.stdout_buf;
    // TIG6: string/string relational comparison is bool — the old rule only
    // admitted native-numeric pairs and left every other comparable pair open.
    EXPECT_NE(strstr(result.stdout_buf,
        "<AST_NODE_BINARY <op \"<\"> <value_type \"bool\">"), nullptr)
        << result.stdout_buf;
    // No relational node may still report `any` in this fixture.
    EXPECT_EQ(strstr(result.stdout_buf,
        "<AST_NODE_BINARY <op \"<\"> <value_type \"any\">"), nullptr)
        << result.stdout_buf;

    shell_result_free(&result);
}

TEST(TypeInferenceStructuralTest, IP2SysFuncRowsResolvePreciseResults) {
    // IP2 [Type_Infer TI4/TIG4]: registry rows derive a precise success type
    // from the call site instead of falling back to `any`.
    const char* args[] = {LAMBDA_EXE, "--emit-ast-dump",
        "test/lambda/type_infer_ip2.ls", NULL};
    ShellOptions options = {0};
    options.timeout_ms = 10000;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    ASSERT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
    ASSERT_NE(result.stdout_buf, nullptr);

    // Real-scalar transcendentals and carrier-preserving rounding → float;
    // text transforms → string; order-preserving collection ops → array.
    EXPECT_NE(strstr(result.stdout_buf, "CALL_EXPR <value_type \"float\">"), nullptr)
        << result.stdout_buf;
    EXPECT_NE(strstr(result.stdout_buf, "CALL_EXPR <value_type \"string\">"), nullptr)
        << result.stdout_buf;
    EXPECT_NE(strstr(result.stdout_buf, "CALL_EXPR <value_type \"array\">"), nullptr)
        << result.stdout_buf;
    // Every sys-func call in this fixture must be resolved; none may remain open.
    EXPECT_EQ(strstr(result.stdout_buf, "CALL_EXPR <value_type \"any\">"), nullptr)
        << result.stdout_buf;

    shell_result_free(&result);
}

TEST(TypeInferenceStructuralTest, IP6JsOperatorsPublishPreciseTypes) {
    // IP6 [Type_Infer TIG13/TI2]: JS binary expressions publish the type the
    // operator produces. Every one of them used to be typed `float`.
    const char* args[] = {LAMBDA_EXE, "--emit-js-ast-dump",
        "test/js/type_infer_ip6.js", NULL};
    ShellOptions options = {0};
    options.timeout_ms = 10000;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    ASSERT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
    ASSERT_NE(result.stdout_buf, nullptr);

    // Equality, relational and membership tests are predicates.
    EXPECT_NE(strstr(result.stdout_buf,
        "<op \"strict_eq\"> <value_type \"bool\">"), nullptr) << result.stdout_buf;
    EXPECT_NE(strstr(result.stdout_buf,
        "<op \"lt\"> <value_type \"bool\">"), nullptr) << result.stdout_buf;
    EXPECT_NE(strstr(result.stdout_buf,
        "<op \"in\"> <value_type \"bool\">"), nullptr) << result.stdout_buf;
    // `+` is overloaded: string concatenation and numeric addition both appear.
    EXPECT_NE(strstr(result.stdout_buf,
        "<op \"add\"> <value_type \"string\">"), nullptr) << result.stdout_buf;
    EXPECT_NE(strstr(result.stdout_buf,
        "<op \"add\"> <value_type \"float\">"), nullptr) << result.stdout_buf;
    // JS numbers are binary64: a bitwise result is still a number, and typing
    // it `int` would claim a carrier the lowering does not produce.
    EXPECT_NE(strstr(result.stdout_buf,
        "<op \"bit_or\"> <value_type \"float\">"), nullptr) << result.stdout_buf;
    // No comparison may still report the old blanket `float`.
    EXPECT_EQ(strstr(result.stdout_buf,
        "<op \"strict_eq\"> <value_type \"float\">"), nullptr) << result.stdout_buf;

    shell_result_free(&result);
}

TEST(TypeContractMetadataTest, ImplicitParameterErrorMatchArmIsLinted) {
    const char* args[] = {LAMBDA_EXE, "test/lambda/type_implicit_param_match_lint.ls", NULL};
    ShellOptions options = {0};
    options.merge_stderr = true;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);

    ASSERT_EQ(result.exit_code, 0) << (result.stdout_buf ? result.stdout_buf : "");
    ASSERT_NE(result.stdout_buf, nullptr);
    EXPECT_NE(strstr(result.stdout_buf,
        "lambda_match_lint: line 3: `case error:` is unreachable for implicit parameter 'value'; declare 'value: any' to accept error values"),
        nullptr);
    EXPECT_EQ(strstr(result.stdout_buf, "line 11: `case error:` is unreachable"), nullptr);

    shell_result_free(&result);
}

//==============================================================================
// Numeric boundary-admission tests
//==============================================================================

TEST(NumericBoundaryAdmissionTest, ExactScalarConversionsPreserveTargetTags) {
    Item converted = ItemError;

    ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(3.0), &TYPE_INT, &converted));
    EXPECT_EQ(get_type_id(converted), LMD_TYPE_INT);
    EXPECT_EQ(lambda_int_item_to_i64(converted), 3);
    EXPECT_FALSE(lambda_numeric_boundary_admit(push_d(3.5), &TYPE_INT, &converted));

    struct SignedBoundaryCase {
        Type* target;
        NumSizedType tag;
        double lower;
        double upper;
    } signed_cases[] = {
        {&TYPE_I8, NUM_INT8, -128.0, 127.0},
        {&TYPE_I16, NUM_INT16, -32768.0, 32767.0},
        {&TYPE_I32, NUM_INT32, -2147483648.0, 2147483647.0},
    };
    for (const SignedBoundaryCase& test : signed_cases) {
        ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(test.lower), test.target, &converted));
        EXPECT_EQ(get_type_id(converted), LMD_TYPE_NUM_SIZED);
        EXPECT_EQ(converted.get_num_type(), test.tag);
        EXPECT_EQ(converted.get_num_sized_as_int64(), (int64_t)test.lower);
        EXPECT_FALSE(lambda_numeric_boundary_admit(push_d(test.lower - 1.0),
            test.target, &converted));
        ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(test.upper), test.target, &converted));
        EXPECT_EQ(converted.get_num_sized_as_int64(), (int64_t)test.upper);
        EXPECT_FALSE(lambda_numeric_boundary_admit(push_d(test.upper + 1.0),
            test.target, &converted));
    }

    struct UnsignedBoundaryCase {
        Type* target;
        NumSizedType tag;
        double upper;
    } unsigned_cases[] = {
        {&TYPE_U8, NUM_UINT8, 255.0},
        {&TYPE_U16, NUM_UINT16, 65535.0},
        {&TYPE_U32, NUM_UINT32, 4294967295.0},
    };
    for (const UnsignedBoundaryCase& test : unsigned_cases) {
        ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(0.0), test.target, &converted));
        EXPECT_EQ(get_type_id(converted), LMD_TYPE_NUM_SIZED);
        EXPECT_EQ(converted.get_num_type(), test.tag);
        EXPECT_EQ(converted.get_num_sized_as_int64(), 0);
        EXPECT_FALSE(lambda_numeric_boundary_admit(push_d(-1.0), test.target, &converted));
        ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(test.upper), test.target, &converted));
        EXPECT_EQ(converted.get_num_sized_as_int64(), (int64_t)test.upper);
        EXPECT_FALSE(lambda_numeric_boundary_admit(push_d(test.upper + 1.0),
            test.target, &converted));
    }

    ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(16777216.0), &TYPE_F32, &converted));
    EXPECT_EQ(converted.get_num_type(), NUM_FLOAT32);
    EXPECT_FALSE(lambda_numeric_boundary_admit(push_d(16777217.0), &TYPE_F32, &converted));
    ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(2048.0), &TYPE_F16, &converted));
    EXPECT_EQ(converted.get_num_type(), NUM_FLOAT16);
    EXPECT_FALSE(lambda_numeric_boundary_admit(push_d(2049.0), &TYPE_F16, &converted));

    ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(-0.0), &TYPE_F32, &converted));
    EXPECT_TRUE(signbit(converted.get_num_sized_as_double()));
    // v5 retains shared IEEE poison as part of int while finite values must
    // remain in the exact int53 band.
    ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(NAN), &TYPE_INT, &converted));
    EXPECT_TRUE(lambda_item_is_merged_poison(converted.item));
    EXPECT_TRUE(isnan(lambda_int_item_value(converted)));
    ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(INFINITY), &TYPE_INT, &converted));
    // Admitted inf keeps the shared representation rather than re-tagging into
    // an int-only sentinel, so the Item is the plain inline IEEE bits.
    EXPECT_TRUE(lambda_item_is_merged_poison(converted.item));
    EXPECT_EQ(lambda_int_item_value(converted), INFINITY);
    ASSERT_TRUE(lambda_numeric_boundary_admit(push_d(-INFINITY), &TYPE_INT, &converted));
    EXPECT_EQ(lambda_int_item_value(converted), -INFINITY);

    EXPECT_FALSE(lambda_numeric_boundary_admit(push_d(9007199254740994.0), &TYPE_INT, &converted));
}

//==============================================================================
// Error Code Category Tests
//==============================================================================

class ErrorCodeCategoryTest : public ::testing::Test {
protected:
    void SetUp() override {}
    void TearDown() override {}
};

TEST_F(ErrorCodeCategoryTest, SyntaxErrorCategory) {
    // All 1xx codes should be syntax errors
    EXPECT_TRUE(ERR_IS_SYNTAX(ERR_SYNTAX_ERROR));
    EXPECT_TRUE(ERR_IS_SYNTAX(ERR_UNEXPECTED_TOKEN));
    EXPECT_TRUE(ERR_IS_SYNTAX(ERR_MISSING_TOKEN));
    EXPECT_TRUE(ERR_IS_SYNTAX(ERR_UNTERMINATED_STRING));

    // Should not be other categories
    EXPECT_FALSE(ERR_IS_SEMANTIC(ERR_SYNTAX_ERROR));
    EXPECT_FALSE(ERR_IS_RUNTIME(ERR_SYNTAX_ERROR));
    EXPECT_FALSE(ERR_IS_IO(ERR_SYNTAX_ERROR));
    EXPECT_FALSE(ERR_IS_INTERNAL(ERR_SYNTAX_ERROR));
}

TEST_F(ErrorCodeCategoryTest, SemanticErrorCategory) {
    // All 2xx codes should be semantic errors
    EXPECT_TRUE(ERR_IS_SEMANTIC(ERR_SEMANTIC_ERROR));
    EXPECT_TRUE(ERR_IS_SEMANTIC(ERR_TYPE_MISMATCH));
    EXPECT_TRUE(ERR_IS_SEMANTIC(ERR_UNDEFINED_VARIABLE));
    EXPECT_TRUE(ERR_IS_SEMANTIC(ERR_UNDEFINED_FUNCTION));

    // Should not be other categories
    EXPECT_FALSE(ERR_IS_SYNTAX(ERR_TYPE_MISMATCH));
    EXPECT_FALSE(ERR_IS_RUNTIME(ERR_TYPE_MISMATCH));
}

TEST_F(ErrorCodeCategoryTest, RuntimeErrorCategory) {
    // All 3xx codes should be runtime errors
    EXPECT_TRUE(ERR_IS_RUNTIME(ERR_RUNTIME_ERROR));
    EXPECT_TRUE(ERR_IS_RUNTIME(ERR_NULL_REFERENCE));
    EXPECT_TRUE(ERR_IS_RUNTIME(ERR_DIVISION_BY_ZERO));
    EXPECT_TRUE(ERR_IS_RUNTIME(ERR_INDEX_OUT_OF_BOUNDS));

    // Should not be other categories
    EXPECT_FALSE(ERR_IS_SYNTAX(ERR_RUNTIME_ERROR));
    EXPECT_FALSE(ERR_IS_SEMANTIC(ERR_RUNTIME_ERROR));
}

TEST_F(ErrorCodeCategoryTest, IOErrorCategory) {
    // All 4xx codes should be I/O errors
    EXPECT_TRUE(ERR_IS_IO(ERR_IO_ERROR));
    EXPECT_TRUE(ERR_IS_IO(ERR_FILE_NOT_FOUND));
    EXPECT_TRUE(ERR_IS_IO(ERR_NETWORK_ERROR));

    // Should not be other categories
    EXPECT_FALSE(ERR_IS_SYNTAX(ERR_IO_ERROR));
    EXPECT_FALSE(ERR_IS_RUNTIME(ERR_IO_ERROR));
}

TEST_F(ErrorCodeCategoryTest, InternalErrorCategory) {
    // All 5xx codes should be internal errors
    EXPECT_TRUE(ERR_IS_INTERNAL(ERR_INTERNAL_ERROR));
    EXPECT_TRUE(ERR_IS_INTERNAL(ERR_NOT_IMPLEMENTED));
    EXPECT_TRUE(ERR_IS_INTERNAL(ERR_POOL_EXHAUSTED));

    // Should not be other categories
    EXPECT_FALSE(ERR_IS_SYNTAX(ERR_INTERNAL_ERROR));
    EXPECT_FALSE(ERR_IS_RUNTIME(ERR_INTERNAL_ERROR));
}

//==============================================================================
// Error Creation Tests
//==============================================================================

class ErrorCreationTest : public ::testing::Test {
protected:
    void SetUp() override {}
    void TearDown() override {}
};

TEST_F(ErrorCreationTest, CreateSimpleError) {
    SourceLocation loc = {
        .file = nullptr,
        .line = 0,
        .column = 0
    };
    LambdaError* error = err_create(ERR_SYNTAX_ERROR, "Test error message", &loc);

    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->code, ERR_SYNTAX_ERROR);
    EXPECT_STREQ(error->message, "Test error message");

    err_free(error);
}

TEST_F(ErrorCreationTest, FaultRecordUsesStaticErrorStorage) {
    LambdaFaultRecord record = {};
    lambda_fault_record_init(&record);
    EXPECT_EQ(lambda_fault_record_error(&record), nullptr);

    lambda_fault_record_prepare(&record, LAMBDA_FAULT_SIDE_STACK_EXHAUSTION,
                                ERR_OK);
    LambdaError* error = lambda_fault_record_error(&record);
    ASSERT_NE(error, nullptr);
    EXPECT_TRUE(error->is_static);
    EXPECT_FALSE(error->is_heap);
    EXPECT_EQ(error->code, ERR_STACK_OVERFLOW);
    EXPECT_STREQ(lambda_fault_reason_name(record.reason), "side_stack_exhaustion");
    EXPECT_STREQ(error->message, "Side-stack capacity exhausted");

    // Fault records may be temporarily installed as last_error; ordinary error
    // cleanup must leave their pre-reserved message and embedded storage intact.
    err_free(error);
    EXPECT_EQ(lambda_fault_record_error(&record), error);
    EXPECT_STREQ(error->message, "Side-stack capacity exhausted");
}

TEST_F(ErrorCreationTest, ErrorAllocationFailureBuildsStaticOomFault) {
    LambdaFaultRecord record = {};
    lambda_fault_record_from_error_allocation_failure(&record, ERR_TYPE_MISMATCH);

    LambdaError* error = lambda_fault_record_error(&record);
    ASSERT_NE(error, nullptr);
    EXPECT_TRUE(record.active);
    EXPECT_EQ(record.reason, LAMBDA_FAULT_OUT_OF_MEMORY);
    EXPECT_EQ(record.prior_error_code, ERR_TYPE_MISMATCH);
    EXPECT_EQ(error->code, ERR_OUT_OF_MEMORY);
    EXPECT_TRUE(error->is_static);
    EXPECT_STREQ(error->message, "Out of memory");
}

TEST_F(EvalContextTest, PublishedFaultBelongsToItsEvaluator) {
    LambdaRecoveryFrame frame = {};
    frame.context = &eval;
    lambda_fault_record_prepare(&frame.fault, LAMBDA_FAULT_STACK_OVERFLOW, ERR_OK);
    Item result = runtime_publish_result(&eval, lambda_recovery_frame_fault_item(&eval, &frame));
    lambda_fault_record_init(&frame.fault);

    // reusing a thread for another evaluator must leave the first diagnostic intact.
    ASSERT_TRUE(eval_context_shutdown(&eval));
    EvalContext other = {};
    ASSERT_TRUE(eval_context_init(&other));
    Item oom = lambda_recovery_publish_fault_item(&other, LAMBDA_FAULT_OUT_OF_MEMORY,
        ERR_TYPE_MISMATCH);
    EXPECT_TRUE(eval_context_shutdown(&other));
    ASSERT_TRUE(eval_context_init(&eval));

    EXPECT_EQ(it2err(oom), &other.published_fault.error);
    EXPECT_EQ(other.published_fault.prior_error_code, ERR_TYPE_MISMATCH);
    ASSERT_EQ(it2err(result), &eval.published_fault.error);
    EXPECT_EQ(it2err(eval.result), eval.last_error);
    ASSERT_NE(eval.last_error, nullptr);
    EXPECT_EQ(eval.last_error->code, ERR_STACK_OVERFLOW);
    EXPECT_STREQ(eval.last_error->message, "Stack overflow");
    eval_context_set_last_error(&eval, nullptr);
}

TEST_F(ErrorCreationTest, CreateErrorWithLocation) {
    SourceLocation loc = {
        .file = "test.ls",
        .line = 42,
        .column = 10
    };

    LambdaError* error = err_create(ERR_TYPE_MISMATCH, "Type mismatch error", &loc);

    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->code, ERR_TYPE_MISMATCH);
    EXPECT_EQ(error->location.line, 42u);
    EXPECT_EQ(error->location.column, 10u);
    EXPECT_STREQ(error->location.file, "test.ls");

    err_free(error);
}

TEST(AstBuildAllocationTest, SizedLiteralCopyFailureDoesNotCrash) {
    const char source[] = "1i8";
    Pool* pool = pool_create_sized(64 * 1024);
    ASSERT_NE(pool, nullptr);
    Input* input = Input::create(pool, nullptr);
    ASSERT_NE(input, nullptr);

    Transpiler tp = {};
    tp.source = source;
    tp.pool = pool;
    tp.arena = input->arena;
    tp.name_pool = input->name_pool;
    tp.type_list = input->type_list;
    tp.root = input->root;
    tp.const_list = arraylist_new(16);
    tp.current_scope = (NameScope*)pool_calloc(pool, sizeof(NameScope));
    tp.max_errors = 10;
    ASSERT_NE(tp.const_list, nullptr);
    ASSERT_NE(tp.current_scope, nullptr);

    AstScript* root = nullptr;
    LambdaParseError parse_error = {};
    LambdaSyntaxUnit* syntax = nullptr;
    ASSERT_EQ(lambda_rd_parse_syntax(&tp, source, sizeof(source) - 1,
        &syntax, &parse_error), LAMBDA_PARSE_OK);
    ASSERT_NE(syntax, nullptr);
    // The sized-literal copy is the resolve pass's first tracked allocation,
    // and its failure is what this test covers.
    memtrack_fault_inject(0);
    LambdaParseStatus status = lambda_rd_resolve_syntax(&tp, syntax, &root,
        &parse_error);
    if (status == LAMBDA_PARSE_OK && root) lambda_ast_finalize_script(&tp, root);
    memtrack_fault_clear();
    lambda_rd_destroy_syntax(syntax);

    // D8.2.5: a failed resolve pass cannot publish a partial AST.
    EXPECT_EQ(status, LAMBDA_PARSE_ERROR);
    EXPECT_EQ(root, nullptr);
    EXPECT_GT(tp.error_count, 0);

    arraylist_free(tp.const_list);
    pool_destroy(pool);  // releases the Input too (D5.2.5)
}

TEST(AstBuildReductionTest, SyntaxPhaseDefersBindingUntilResolve) {
    const char source[] =
        "fn outer(value: int) => inner(value)\n"
        "fn inner(value: int) => value + 1\n";
    Pool* pool = pool_create_sized(64 * 1024);
    ASSERT_NE(pool, nullptr);
    Input* input = Input::create(pool, nullptr);
    ASSERT_NE(input, nullptr);

    Transpiler tp = {};
    tp.source = source;
    tp.pool = pool;
    tp.arena = input->arena;
    tp.name_pool = input->name_pool;
    tp.type_list = input->type_list;
    tp.root = input->root;
    tp.const_list = arraylist_new(16);
    tp.current_scope = (NameScope*)pool_calloc(pool, sizeof(NameScope));
    tp.max_errors = 10;
    ASSERT_NE(tp.const_list, nullptr);
    ASSERT_NE(tp.current_scope, nullptr);

    LambdaSyntaxUnit* syntax = nullptr;
    LambdaParseError parse_error = {};
    ASSERT_EQ(lambda_rd_parse_syntax(&tp, source, sizeof(source) - 1,
        &syntax, &parse_error), LAMBDA_PARSE_OK);
    ASSERT_NE(syntax, nullptr);
    // D8.2.5: the syntax phase builds nodes but cannot publish bindings.
    EXPECT_EQ(tp.current_scope->first, nullptr);

    AstScript* root = nullptr;
    ASSERT_EQ(lambda_rd_resolve_syntax(&tp, syntax, &root, &parse_error),
        LAMBDA_PARSE_OK);
    EXPECT_NE(root, nullptr);
    EXPECT_NE(tp.current_scope->first, nullptr);

    lambda_rd_destroy_syntax(syntax);
    arraylist_free(tp.const_list);
    pool_destroy(pool);  // releases the Input too (D5.2.5)
}

TEST_F(ErrorCreationTest, CreateFormattedError) {
    SourceLocation loc = {
        .file = nullptr,
        .line = 0,
        .column = 0
    };
    LambdaError* error = err_createf(ERR_UNDEFINED_VARIABLE, &loc,
        "Variable '%s' not defined in scope", "myVar");

    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->code, ERR_UNDEFINED_VARIABLE);
    EXPECT_NE(strstr(error->message, "myVar"), nullptr);

    err_free(error);
}

TEST_F(ErrorCreationTest, CreateFormattedErrorPreservesLongMessage) {
    char detail[1501];
    memset(detail, 'x', sizeof(detail) - 1);
    detail[sizeof(detail) - 1] = '\0';
    SourceLocation loc = {};

    LambdaError* error = err_createf(ERR_RUNTIME_ERROR, &loc,
        "prefix:%s:suffix", detail);

    ASSERT_NE(error, nullptr);
    size_t expected_length = strlen("prefix:") + strlen(detail) + strlen(":suffix");
    EXPECT_EQ(strlen(error->message), expected_length);
    EXPECT_EQ(error->message[expected_length - strlen(":suffix") - 1], 'x');
    EXPECT_EQ(strstr(error->message, ":suffix"), error->message + expected_length - strlen(":suffix"));

    err_free(error);
}

TEST_F(ErrorCreationTest, CreateErrorWithHelp) {
    SourceLocation loc = {
        .file = nullptr,
        .line = 0,
        .column = 0
    };
    LambdaError* error = err_create(ERR_SYNTAX_ERROR, "Missing semicolon", &loc);
    ASSERT_NE(error, nullptr);

    err_add_help(error, "Consider adding ';' at the end of the statement");

    // after adding help, the help field should not be null
    ASSERT_NE(error->help, nullptr) << "help should be set after err_add_help";

    // check the content - help text contains "adding"
    EXPECT_TRUE(strstr(error->help, "adding") != nullptr)
        << "help text should contain 'adding', got: " << error->help;

    err_free(error);
}

//==============================================================================
// Error Formatting Tests
//==============================================================================

class ErrorFormattingTest : public ::testing::Test {
protected:
    void SetUp() override {}
    void TearDown() override {}
};

TEST_F(ErrorFormattingTest, FormatBasicError) {
    SourceLocation loc = {
        .file = "script.ls",
        .line = 10,
        .column = 5
    };

    LambdaError* error = err_create(ERR_SYNTAX_ERROR, "Unexpected token", &loc);
    char* formatted = err_format(error);

    ASSERT_NE(formatted, nullptr);
    // Check that it contains key elements
    EXPECT_NE(strstr(formatted, "script.ls"), nullptr);
    EXPECT_NE(strstr(formatted, "10"), nullptr);
    EXPECT_NE(strstr(formatted, "Unexpected token"), nullptr);

    free(formatted);
    err_free(error);
}

TEST_F(ErrorFormattingTest, ErrorCodeName) {
    EXPECT_STREQ(err_code_name(ERR_OK), "OK");
    EXPECT_STREQ(err_code_name(ERR_SYNTAX_ERROR), "SYNTAX_ERROR");
    EXPECT_STREQ(err_code_name(ERR_TYPE_MISMATCH), "TYPE_MISMATCH");
    EXPECT_STREQ(err_code_name(ERR_RUNTIME_ERROR), "RUNTIME_ERROR");
    EXPECT_STREQ(err_code_name(ERR_FILE_NOT_FOUND), "FILE_NOT_FOUND");
    EXPECT_STREQ(err_code_name(ERR_INTERNAL_ERROR), "INTERNAL_ERROR");
}

TEST_F(ErrorFormattingTest, ErrorCategoryName) {
    EXPECT_STREQ(err_category_name(ERR_SYNTAX_ERROR), "Syntax");
    EXPECT_STREQ(err_category_name(ERR_TYPE_MISMATCH), "Semantic");
    EXPECT_STREQ(err_category_name(ERR_RUNTIME_ERROR), "Runtime");
    EXPECT_STREQ(err_category_name(ERR_FILE_NOT_FOUND), "I/O");
    EXPECT_STREQ(err_category_name(ERR_INTERNAL_ERROR), "Internal");
}

//==============================================================================
// Source Context Tests
//==============================================================================

class SourceContextTest : public ::testing::Test {
protected:
    void SetUp() override {}
    void TearDown() override {}

    const char* sample_source =
        "let x = 10\n"
        "let y = 20\n"
        "let z = x + y + undefined_var\n"
        "print(z)\n";
};

TEST_F(SourceContextTest, GetSourceLine) {
    // line 1
    char* line1 = err_get_source_line(sample_source, 1);
    ASSERT_NE(line1, nullptr);
    EXPECT_STREQ(line1, "let x = 10");
    free(line1);

    // line 3
    char* line3 = err_get_source_line(sample_source, 3);
    ASSERT_NE(line3, nullptr);
    EXPECT_STREQ(line3, "let z = x + y + undefined_var");
    free(line3);

    // line beyond source
    char* line10 = err_get_source_line(sample_source, 10);
    EXPECT_EQ(line10, nullptr);
}

TEST_F(SourceContextTest, GetSourceLineCount) {
    // sample_source has 4 lines, but trailing newline counts as start of line 5
    int count = err_get_source_line_count(sample_source);
    EXPECT_GE(count, 4);  // at least 4 lines

    // single line with no newline
    EXPECT_EQ(err_get_source_line_count("hello"), 1);

    // empty source
    EXPECT_EQ(err_get_source_line_count(""), 1);
    EXPECT_EQ(err_get_source_line_count(nullptr), 0);
}

TEST_F(SourceContextTest, ExtractContext) {
    SourceLocation loc = {
        .file = "test.ls",
        .line = 3,
        .column = 17,
        .end_line = 3,
        .end_column = 29,  // span "undefined_var"
        .source = nullptr
    };

    LambdaError* error = err_create(ERR_UNDEFINED_VARIABLE, "undefined variable 'undefined_var'", &loc);

    // extract context (stores source reference)
    err_extract_context(error, sample_source, 2);
    EXPECT_EQ(error->location.source, sample_source);

    err_free(error);
}

TEST_F(SourceContextTest, FormatWithContextLines) {
    SourceLocation loc = {
        .file = "test.ls",
        .line = 3,
        .column = 17,
        .end_line = 3,
        .end_column = 29,
        .source = nullptr
    };

    LambdaError* error = err_create(ERR_UNDEFINED_VARIABLE, "undefined variable 'undefined_var'", &loc);
    err_extract_context(error, sample_source, 1);

    char* formatted = err_format_with_context(error, 1);
    ASSERT_NE(formatted, nullptr);

    // should contain location prefix
    EXPECT_NE(strstr(formatted, "test.ls:3:17"), nullptr)
        << "Should contain location prefix\n" << formatted;

    // should contain error code
    EXPECT_NE(strstr(formatted, "E202"), nullptr)
        << "Should contain error code\n" << formatted;

    // should contain the error line
    EXPECT_NE(strstr(formatted, "let z = x + y + undefined_var"), nullptr)
        << "Should contain source line\n" << formatted;

    // should contain carets for span
    EXPECT_NE(strstr(formatted, "^"), nullptr)
        << "Should contain caret pointer\n" << formatted;

    free(formatted);
    err_free(error);
}

TEST_F(SourceContextTest, FormatWithMultipleContextLines) {
    SourceLocation loc = {
        .file = "script.ls",
        .line = 3,
        .column = 5,
        .end_line = 3,
        .end_column = 5,
        .source = nullptr
    };

    LambdaError* error = err_create(ERR_TYPE_MISMATCH, "expected int, found string", &loc);
    err_extract_context(error, sample_source, 2);

    char* formatted = err_format_with_context(error, 2);
    ASSERT_NE(formatted, nullptr);

    // with context_lines=2, should show lines 1,2,3,4,5 (but only 4 exist)
    EXPECT_NE(strstr(formatted, "let x = 10"), nullptr)
        << "Should contain context line before\n" << formatted;
    EXPECT_NE(strstr(formatted, "let y = 20"), nullptr)
        << "Should contain context line before\n" << formatted;
    EXPECT_NE(strstr(formatted, "let z ="), nullptr)
        << "Should contain error line\n" << formatted;

    free(formatted);
    err_free(error);
}

//==============================================================================
// JSON Output Tests
//==============================================================================

class JSONOutputTest : public ::testing::Test {
protected:
    void SetUp() override {}
    void TearDown() override {}
};

TEST_F(JSONOutputTest, FormatSingleError) {
    SourceLocation loc = {
        .file = "test.ls",
        .line = 10,
        .column = 5,
        .end_line = 10,
        .end_column = 15,
        .source = nullptr
    };

    LambdaError* error = err_create(ERR_TYPE_MISMATCH, "expected int, found string", &loc);
    char* json = err_format_json(error);

    ASSERT_NE(json, nullptr);

    // check JSON structure
    EXPECT_NE(strstr(json, "\"code\": 201"), nullptr) << "Should contain error code\n" << json;
    EXPECT_NE(strstr(json, "\"name\": \"TYPE_MISMATCH\""), nullptr) << "Should contain error name\n" << json;
    EXPECT_NE(strstr(json, "\"category\": \"Semantic\""), nullptr) << "Should contain category\n" << json;
    EXPECT_NE(strstr(json, "\"message\": \"expected int, found string\""), nullptr) << "Should contain message\n" << json;
    EXPECT_NE(strstr(json, "\"file\": \"test.ls\""), nullptr) << "Should contain file\n" << json;
    EXPECT_NE(strstr(json, "\"line\": 10"), nullptr) << "Should contain line\n" << json;
    EXPECT_NE(strstr(json, "\"column\": 5"), nullptr) << "Should contain column\n" << json;

    free(json);
    err_free(error);
}

TEST_F(JSONOutputTest, FormatErrorWithHelp) {
    SourceLocation loc = { .file = "test.ls", .line = 5, .column = 1 };
    LambdaError* error = err_create(ERR_UNDEFINED_VARIABLE, "variable 'x' not defined", &loc);
    err_add_help(error, "Did you mean 'y'?");

    char* json = err_format_json(error);
    ASSERT_NE(json, nullptr);

    EXPECT_NE(strstr(json, "\"help\": \"Did you mean 'y'?\""), nullptr)
        << "Should contain help text\n" << json;

    free(json);
    err_free(error);
}

TEST_F(JSONOutputTest, FormatErrorArray) {
    SourceLocation loc1 = { .file = "test.ls", .line = 5, .column = 1 };
    SourceLocation loc2 = { .file = "test.ls", .line = 10, .column = 8 };

    LambdaError* errors[2];
    errors[0] = err_create(ERR_SYNTAX_ERROR, "unexpected token", &loc1);
    errors[1] = err_create(ERR_TYPE_MISMATCH, "type mismatch", &loc2);

    char* json = err_format_json_array(errors, 2);
    ASSERT_NE(json, nullptr);

    // check structure
    EXPECT_NE(strstr(json, "\"errors\":"), nullptr) << "Should contain errors array\n" << json;
    EXPECT_NE(strstr(json, "\"errorCount\": 2"), nullptr) << "Should contain count\n" << json;
    EXPECT_NE(strstr(json, "SYNTAX_ERROR"), nullptr) << "Should contain first error\n" << json;
    EXPECT_NE(strstr(json, "TYPE_MISMATCH"), nullptr) << "Should contain second error\n" << json;

    free(json);
    err_free(errors[0]);
    err_free(errors[1]);
}

TEST_F(JSONOutputTest, EscapeSpecialCharacters) {
    SourceLocation loc = { .file = "path/to/file.ls", .line = 1, .column = 1 };
    LambdaError* error = err_create(ERR_SYNTAX_ERROR, "unexpected \"quote\" and \\backslash", &loc);

    char* json = err_format_json(error);
    ASSERT_NE(json, nullptr);

    // special chars should be escaped
    EXPECT_NE(strstr(json, "\\\"quote\\\""), nullptr)
        << "Quotes should be escaped\n" << json;
    EXPECT_NE(strstr(json, "\\\\backslash"), nullptr)
        << "Backslash should be escaped\n" << json;

    free(json);
    err_free(error);
}

//==============================================================================
// Stack Trace Tests (basic - full test requires runtime context)
//==============================================================================

class StackTraceTest : public ::testing::Test {
protected:
    void SetUp() override {}
    void TearDown() override {}
};

TEST_F(StackTraceTest, CaptureStackTraceWithoutDebugInfo) {
    // Capture stack trace without debug info table
    StackFrame* trace = err_capture_stack_trace(nullptr, 10);

    // Should return something (or NULL if not supported)
    // The frames might have unknown function names
    if (trace) {
        // Verify the linked list structure
        int count = 0;
        StackFrame* frame = trace;
        while (frame && count < 20) {
            count++;
            frame = frame->next;
        }
        EXPECT_GT(count, 0);

        err_free_stack_trace(trace);
    }
}

TEST_F(StackTraceTest, RawStackTraceUsesSharedDefaultDepth) {
    RawStackTrace* trace = err_capture_raw_stack_trace(nullptr, 0);
    ASSERT_NE(trace, nullptr);
    EXPECT_EQ(trace->max_frames, LAMBDA_ERROR_STACK_TRACE_DEFAULT_MAX_FRAMES);
    err_free_raw_stack_trace(trace);
}

//==============================================================================
// Error Chaining Tests
//==============================================================================

class ErrorChainingTest : public ::testing::Test {
protected:
    void SetUp() override {}
    void TearDown() override {}
};

TEST_F(ErrorChainingTest, ChainedErrors) {
    SourceLocation loc1 = { .file = "main.ls", .line = 50 };
    SourceLocation loc2 = { .file = "util.ls", .line = 20 };

    LambdaError* cause = err_create(ERR_FILE_NOT_FOUND, "Config file missing", &loc2);
    LambdaError* error = err_create(ERR_IO_ERROR, "Failed to initialize", &loc1);
    error->cause = cause;

    EXPECT_NE(error->cause, nullptr);
    EXPECT_EQ(error->cause->code, ERR_FILE_NOT_FOUND);

    // Format should include both errors
    char* formatted = err_format_with_context(error, 0);
    EXPECT_NE(strstr(formatted, "Failed to initialize"), nullptr);
    EXPECT_NE(strstr(formatted, "Caused by"), nullptr);
    EXPECT_NE(strstr(formatted, "Config file missing"), nullptr);

    free(formatted);
    err_free(error);  // should also free cause
}

//==============================================================================
// Negative Test Helpers
//==============================================================================

// Helper to run Lambda script and capture output
struct ScriptResult {
    int exit_code;
    std::string output;
    std::string error_output;
};

ScriptResult run_lambda_script(const char* script_path, bool procedural = false,
                               const char* tier = NULL, bool static_warning = false) {
    ScriptResult result;
    const char* args[6];
    int count = 0;
    args[count++] = LAMBDA_EXE;
    if (procedural) args[count++] = "run";
    args[count++] = "--no-log";
    if (static_warning) args[count++] = "--static-warning";
    args[count++] = script_path;
    args[count] = NULL;
    ShellOptions options = {0};
    options.merge_stderr = true;
    const ShellEnvEntry env[] = {{"LAMBDA_EXEC_BACKEND", tier}, {NULL, NULL}};
    if (tier) options.env = env;
    // Negative paths are untrusted test data and must not be interpolated into a shell command.
    ShellResult shell_result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    if (shell_result.stdout_buf) {
        result.output.assign(shell_result.stdout_buf, shell_result.stdout_len);
    }
    result.exit_code = shell_result.exit_code;
    shell_result_free(&shell_result);
    return result;
}

//==============================================================================
// Negative Script Tests - Verify proper error reporting
//==============================================================================

class NegativeScriptTest : public ::testing::Test {
protected:
    void SetUp() override {}
    void TearDown() override {}

    void ExpectErrorWithoutCrash(const char* script_path) {
        ScriptResult result = run_lambda_script(script_path);

        // Should NOT crash
        EXPECT_EQ(result.output.find("Segmentation fault"), std::string::npos)
            << "Script crashed: " << script_path;
        EXPECT_EQ(result.output.find("SIGABRT"), std::string::npos)
            << "Script aborted: " << script_path;
        EXPECT_EQ(result.output.find("core dumped"), std::string::npos)
            << "Script core dumped: " << script_path;
    }

    void ExpectErrorCode(const char* script_path, const char* expected_error_indicator) {
        ScriptResult result = run_lambda_script(script_path);

        // Should contain error indicator
        bool has_error = result.output.find(expected_error_indicator) != std::string::npos ||
                        result.output.find("[ERR!]") != std::string::npos ||
                        result.output.find("error") != std::string::npos;

        EXPECT_TRUE(has_error) << "Expected error for: " << script_path
                               << "\nOutput: " << result.output;
    }

    void ExpectErrorMessage(const char* script_path, const char* expected_message) {
        ScriptResult result = run_lambda_script(script_path);

        EXPECT_NE(result.exit_code, 0) << "Expected script to fail: " << script_path;
        EXPECT_NE(strstr(result.output.c_str(), expected_message), nullptr)
            << "Expected diagnostic text for: " << script_path
            << "\nExpected: " << expected_message
            << "\nOutput: " << result.output;
    }

    void ExpectRuntimeErrorMessage(const char* script_path, const char* expected_message) {
        ScriptResult result = run_lambda_script(script_path, true);

        EXPECT_NE(result.exit_code, 0) << "Expected runtime script to fail: " << script_path;
        EXPECT_NE(strstr(result.output.c_str(), expected_message), nullptr)
            << "Expected runtime diagnostic text for: " << script_path
            << "\nExpected: " << expected_message
            << "\nOutput: " << result.output;
    }

    // Warning excerpts can quote the next source line. Only an emitted marker
    // at the start of an output line proves that the tail actually ran.
    void ExpectRejectedOnEveryTier(const char* script_path, bool procedural,
            const char* expected_message) {
        static const char* const tiers[] = {"interp", "jit", "auto"};
        for (const char* tier : tiers) {
            ScriptResult result = run_lambda_script(script_path, procedural, tier);
            EXPECT_NE(result.exit_code, 0) << script_path << " tier=" << tier;
            EXPECT_NE(strstr(result.output.c_str(), expected_message), nullptr)
                << script_path << " tier=" << tier << "\n" << result.output;
            EXPECT_EQ(strstr(result.output.c_str(), "\nbound:"), nullptr)
                << script_path << " tier=" << tier << "\n" << result.output;
        }
    }
};

TEST_F(NegativeScriptTest, RecordReturnProofRetainsFailedSpread) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/record_return_spread_error.ls", false,
        "error[E208]");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/record_return_nested_spread_error.ls", false,
        "error[E208]");
}

// Syntax error tests
TEST_F(NegativeScriptTest, InheritedFieldDiagnosticUsesTheWrittenField) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/inherited_field_location.ls", false,
        "inherited_field_location.ls:7:5: error[E209]: duplicate definition of 'sound'");
}

TEST_F(NegativeScriptTest, ImportedParseErrorIsReportedOncePerTier) {
    for (const char* tier : {"interp", "jit", "auto"}) {
        ScriptResult result = run_lambda_script("test/lambda/negative/import_parse_error_driver.ls", false, tier);
        EXPECT_NE(result.exit_code, 0);
        const char* first = strstr(result.output.c_str(), "import_parse_error_bad.ls:3:1: error[E100]");
        ASSERT_NE(first, nullptr) << result.output;
        EXPECT_EQ(strstr(first + 1, "import_parse_error_bad.ls:3:1: error[E100]"), nullptr) << result.output;
    }
}

TEST_F(NegativeScriptTest, RuntimeCallDiagnosticsUseSourceNamesOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/array_count_resized_binding.ls", true,
        "type check at argument 1 of takes3 failed: expected int[3]");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/sysfunc_shadow_not_callable.ls", false,
        "error[E212]: cannot call non-function value");
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/typed_literal_required_dynamic_null.ls", true,
        "typed_literal_required_dynamic_null.ls:8:9: error[E201]: type check at declaration 'c' failed: expected Cell, got map; validator at .k:");
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/typed_literal_required_array_null.ls", true,
        "typed_literal_required_array_null.ls:10:9: error[E201]: type check at declaration 'g' failed: expected Grid, got map; validator at .cells:");
}

TEST_F(NegativeScriptTest, DuplicateLiteralKeys) {
    const struct { const char* path; int duplicates; } scripts[] = {
        {"test/lambda/negative/semantic/duplicate_map_keys.ls", 6},
        {"test/lambda/negative/semantic/duplicate_attribute_keys.ls", 5},
        {"test/lambda/negative/semantic/duplicate_namespace_keys.ls", 3}
    };
    const char* tiers[] = {"interp", "jit", "auto"};
    const bool modes[] = {false, true};
    for (const auto& script : scripts) {
        for (const char* tier : tiers) {
            for (bool relaxed : modes) {
                // every invalid literal is diagnosed, also under --static-warning.
                ScriptResult result = run_lambda_script(script.path, false, tier, relaxed);
                EXPECT_NE(result.exit_code, 0) << script.path << " tier=" << tier;
                int duplicates = 0;
                const char* cursor = result.output.c_str();
                while ((cursor = strstr(cursor, "error[E242]"))) {
                    duplicates++;
                    cursor++;
                }
                EXPECT_EQ(duplicates, script.duplicates) << result.output;
                EXPECT_EQ(strstr(result.output.c_str(), "\n\"bound:"), nullptr)
                    << result.output;
            }
        }
    }
}

TEST_F(NegativeScriptTest, SyntaxErrorMalformedRange) {
    ExpectErrorWithoutCrash("test/lambda/negative/test_syntax_errors.ls");
}

TEST_F(NegativeScriptTest, OldBareStringPatternSyntaxIsRejected) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_old_bare.ls",
        "Unexpected syntax near");
}

// GM5v2/GM8/GM9: grammar declarations report through the script compiler's
// diagnostics (GM5.2); lint warnings never fail the compile.
TEST_F(NegativeScriptTest, GrammarIndirectLeftRecursion) {
    ExpectErrorMessage("test/lambda/negative/semantic/grammar_indirect_left_recursion.ls",
        "error[E215]: grammar 'g': rule 'a' is left-recursive through another rule (a -> b -> a)");
}

TEST_F(NegativeScriptTest, GrammarNullablePrefixLeftRecursion) {
    ExpectErrorMessage("test/lambda/negative/semantic/grammar_nullable_left_recursion.ls",
        "rule 'c' is left-recursive through a nullable prefix or a group");
}

TEST_F(NegativeScriptTest, GrammarUndefinedRuleIsAnUndefinedType) {
    ExpectErrorMessage("test/lambda/negative/semantic/grammar_undefined_rule.ls",
        "error[E204]: grammar 'g': no rule named 'missing'");
}

TEST_F(NegativeScriptTest, GrammarDuplicateRule) {
    ExpectErrorMessage("test/lambda/negative/semantic/grammar_duplicate_rule.ls",
        "error[E209]: grammar 'g': rule 'a' is defined twice");
}

// S8.1.3v2: an index annotation names a key class and must restate the
// `at`/`of` axis; `symbol` contradicts `of`, which walks IntKeys only.
TEST_F(NegativeScriptTest, ForOfAxisContradictedByIndexType) {
    ExpectErrorMessage("test/lambda/negative/semantic/for_of_axis_conflict.ls",
        "for index type contradicts the `at`/`of` axis");
}

TEST_F(NegativeScriptTest, GrammarQuotedNameIsARuleName) {
    ExpectErrorMessage("test/lambda/negative/semantic/grammar_quoted_rule_name.ls",
        "error[E204]: grammar 'g': no rule named 'x'");
}

TEST_F(NegativeScriptTest, GrammarImportUnknownGrammar) {
    ExpectErrorMessage("test/lambda/negative/semantic/grammar_import_unknown.ls",
        "error[E204]: grammar 'g': no grammar named 'nope' to import");
}

TEST_F(NegativeScriptTest, GrammarSpaceRuleIsATokenRule) {
    ExpectErrorMessage("test/lambda/negative/semantic/grammar_space_syntax_rule.ls",
        "the space rule is a token rule; write `space := ...`");
}

TEST_F(NegativeScriptTest, GrammarIsABarredBindingName) {
    ExpectErrorMessage("test/lambda/negative/semantic/grammar_reserved_binding.ls",
        "'grammar' is a reserved keyword and cannot be used as a name");
}

TEST_F(NegativeScriptTest, GrammarBodySyntaxError) {
    ExpectErrorMessage("test/lambda/negative/syntax/grammar_body_syntax.ls",
        "expected ',' or '|' between items, or the next rule");
}

TEST_F(NegativeScriptTest, GrammarUnterminatedBody) {
    ExpectErrorMessage("test/lambda/negative/syntax/grammar_unterminated.ls",
        "expected '}' closing the grammar body");
}

// GM13: `~` marks a token, whose first character the space is kept away from
TEST_F(NegativeScriptTest, GrammarImmediateMarksATokenRule) {
    ExpectErrorMessage("test/lambda/negative/semantic/grammar_immediate_syntax_rule.ls",
        "error[E200]: grammar 'g': `~` marks a literal or a `:=` rule, and 'b' is a `=` rule");
}

TEST_F(NegativeScriptTest, GrammarImmediateMarksOneAtom) {
    ExpectErrorMessage("test/lambda/negative/syntax/grammar_immediate_group.ls",
        "error[E100]: grammar 'g': `~` marks a literal or a rule name");
}

TEST_F(NegativeScriptTest, GrammarLintWarnsWithoutFailing) {
    ScriptResult result = run_lambda_script("test/lambda/negative/semantic/grammar_lint.ls");
    EXPECT_EQ(result.exit_code, 0) << result.output;
    static const char* const warnings[] = {
        "rule 'expr': prec(2, ...) has no associativity",
        "rule 'expr': left-recursive alternatives without prec are read as prec.left(0)",
        "rule 'start': alternative 4 can match nothing and always succeeds",
        "rule 'op': moved \"<=\" before \"<\"",
        "rule 'op': moved \"<<\" before \"<\"",
        "rule 'cap': alternative 2 starts with \"<=\", which alternative 1 (\"<\") captures first",
        "rule 'opt': alternative 1 can match nothing",
        "rule 'rep': a repetition of something that can match nothing",
        "rule 'two': alternatives 1 and 2 both begin with 'pair'",
        "rule 'unused': the rule is never used",
        "grammar 'lint': the grammar has no `space` rule",
        "rule 'space': the first rule is the entry of `parse(text, g)`, and it is the space rule",
    };
    for (const char* warning : warnings) {
        EXPECT_NE(strstr(result.output.c_str(), warning), nullptr)
            << "missing lint warning: " << warning << "\n" << result.output;
    }
    EXPECT_NE(strstr(result.output.c_str(), "\"compiled\""), nullptr) << result.output;
}

// S11.1.2v4: inferred domains are checked on every execution tier.

TEST_F(NegativeScriptTest, PatternDomainlessChar) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/pattern_domainless_char.ls", false,
        "a pattern needs a string or symbol domain");
}

TEST_F(NegativeScriptTest, PatternDomainlessSequence) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/pattern_domainless_sequence.ls", false,
        "a pattern needs a string or symbol domain");
}

TEST_F(NegativeScriptTest, PatternDomainlessGroup) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/pattern_domainless_group.ls", false,
        "a pattern needs a string or symbol domain");
}

TEST_F(NegativeScriptTest, PatternMixedUnion) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/pattern_mixed_union.ls", false,
        "a pattern cannot mix string and symbol domains");
}

TEST_F(NegativeScriptTest, PatternMixedReference) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/pattern_mixed_reference.ls", false,
        "a pattern cannot mix string and symbol domains");
}

TEST_F(NegativeScriptTest, PatternMixedRange) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/pattern_mixed_range.ls", false,
        "a pattern cannot mix string and symbol domains");
}

TEST_F(NegativeScriptTest, PatternRetiredTag) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/pattern_retired_tag.ls", false,
        "Unexpected syntax near");
}

TEST_F(NegativeScriptTest, PatternEscapeOutside) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/pattern_escape_outside.ls", false,
        "Unexpected syntax near");
}

TEST_F(NegativeScriptTest, PatternBareClass) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/pattern_bare_class.ls", false,
        "`d` is not defined before this pattern");
}

TEST_F(NegativeScriptTest, MixedQuotedPatternDomainsAreRejected) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_symbol_literal.ls",
        "a pattern cannot mix string and symbol domains");
}

TEST_F(NegativeScriptTest, BarePatternClassLetterResolvesAsAName) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_reserved_class.ls",
        "`d` is not a pattern");
}

// S11.1.2v3: island `!` complements a single-character set; any other operand
// had compiled to nothing, silently changing what the pattern matched.
TEST_F(NegativeScriptTest, PatternNegationNeedsSingleCharacterSet) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_negation_non_set.ls",
        "`!` in a pattern negates a single character");
}

// S11.1.3: range bounds in a pattern are single characters.
TEST_F(NegativeScriptTest, PatternRangeBoundsAreSingleCharacters) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_range_bound.ls",
        "a range in a pattern runs between two single characters");
}

// S11.1.2v3 (SP20): `|` is an island's only binary operator; an island `&` had
// compiled to a lookahead RE2 rejects, so the pattern silently matched nothing.
TEST_F(NegativeScriptTest, PatternIntersectionNamesWholePatternForm) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_intersection.ls",
        "`&` is not a pattern operator: intersect whole patterns");
}

// A name a pattern cannot use had compiled to nothing, so the pattern silently
// matched only "". Each is now a compile error at the name.
TEST_F(NegativeScriptTest, PatternUnknownNameIsUndefined) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_unknown_name.ls",
        "`dw` is not defined before this pattern");
}

// S11.4.12: a top-level pattern may name a later one (type_forward_reference.ls),
// but a pattern cannot recurse.
TEST_F(NegativeScriptTest, PatternCycleIsE240) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_cycle.ls",
        "pattern `A` refers to itself: a pattern cannot recurse");
}

// S11.4.12: a type cycle must pass through a structural position.
TEST_F(NegativeScriptTest, TypeAliasCycleIsE240) {
    ExpectErrorMessage("test/lambda/negative/semantic/type_cycle_alias.ls",
        "type 'A' refers to itself through no structural position");
}

TEST_F(NegativeScriptTest, InvalidTypeCyclesRejectInEveryMode) {
    const char* scripts[] = {
        "test/lambda/negative/semantic/type_cycle_union_value.ls",
        "test/lambda/negative/semantic/type_cycle_alias.ls",
        "test/lambda/negative/semantic/type_cycle_occurrence.ls",
        "test/lambda/negative/semantic/type_cycle_function.ls",
        "test/lambda/negative/semantic/string_pattern_cycle.ls",
    };
    const char* tiers[] = {"interp", "auto", "jit"};
    // S11.4.12v2: relaxed checking cannot make an invalid cycle executable.
    for (const char* script : scripts) for (const char* tier : tiers) {
        for (bool relaxed : {false, true}) {
            ScriptResult result = run_lambda_script(script, false, tier, relaxed);
            EXPECT_EQ(result.exit_code, 1) << script << " tier=" << tier
                << " relaxed=" << relaxed << "\n" << result.output;
            EXPECT_NE(strstr(result.output.c_str(), "error[E240]"), nullptr)
                << script << " tier=" << tier << " relaxed=" << relaxed
                << "\n" << result.output;
        }
    }
}

TEST_F(NegativeScriptTest, TypeOccurrenceCycleIsE240) {
    ExpectErrorMessage("test/lambda/negative/semantic/type_cycle_occurrence.ls",
        "type 'D' refers to itself through no structural position");
}

TEST_F(NegativeScriptTest, TypeFunctionCycleIsE240) {
    ExpectErrorMessage("test/lambda/negative/semantic/type_cycle_function.ls",
        "type 'R' refers to itself through no structural position");
}

// S11.4.12: an unknown type name is E204, never `any`; a block-local type is
// visible from its declaration on.
TEST_F(NegativeScriptTest, UnknownTypeNameIsE204) {
    ExpectErrorMessage("test/lambda/negative/semantic/type_unknown_name.ls",
        "unknown type 'Nope'");
}

TEST_F(NegativeScriptTest, BlockLocalTypeForwardReferenceIsE204) {
    ExpectErrorMessage("test/lambda/negative/semantic/type_local_forward.ls",
        "unknown type 'L2'");
}

TEST_F(NegativeScriptTest, PatternNameMustBeAPattern) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_not_a_pattern.ls",
        "`N` is not a pattern: a pattern names only patterns");
}

// S16.8.6v3: a count inside a pattern takes the type-position spellings; its
// text had reached the regex unchecked.
TEST_F(NegativeScriptTest, PatternCountSpellingIsChecked) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_count_spelling.ls",
        "a count is `{n}`, `{n,m}` or `{n+}`");
}

TEST_F(NegativeScriptTest, PatternOpenCountNamesItsReplacement) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_open_count.ls",
        "`T{n,}` is not the open count");
}

// Counts the regex engine refuses left the pattern silently matching nothing.
TEST_F(NegativeScriptTest, PatternCountBoundsAreOrdered) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_count_order.ls",
        "a count `{n,m}` in a pattern needs n no greater than m");
}

TEST_F(NegativeScriptTest, PatternCountHasEngineLimit) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_count_limit.ls",
        "a count in a pattern is at most 1000");
}

TEST_F(NegativeScriptTest, PatternTheEngineRefusesIsACompileError) {
    ExpectErrorMessage("test/lambda/negative/semantic/string_pattern_too_large.ls",
        "this pattern cannot be compiled");
}

// S11.1.6v2/S16.8.6v3: a count on a *run* is the occurrence family, spelled as
// in regex. The bracket forms it replaced name their replacement rather than
// changing meaning under the same spelling.
TEST_F(NegativeScriptTest, RetiredUnboundedOccurrenceNamesItsReplacement) {
    ExpectErrorMessage("test/lambda/negative/semantic/occurrence_retired_plus.ls",
        "are retired: write `T{n+}` or `T{n,m}` for a run of T");
}

TEST_F(NegativeScriptTest, RetiredRangedOccurrenceNamesItsReplacement) {
    ExpectErrorMessage("test/lambda/negative/semantic/occurrence_retired_range.ls",
        "`[T{n,m}]` for an array of one");
}

// S11.1.1v3: an array suffix may follow an array suffix (`int[2][3]`), and a
// retired count in that position still names its replacement.
TEST_F(NegativeScriptTest, RetiredCountAfterArraySuffixNamesItsReplacement) {
    ExpectErrorMessage("test/lambda/negative/semantic/array_rank_retired_count.ls",
        "are retired: write `T{n+}` or `T{n,m}` for a run of T");
}

// S17.8.1: an unknown option name in a literal options map is a compile-time
// error, naming the option and the function.
TEST_F(NegativeScriptTest, IoGrepUnknownLiteralOptionIsCompileError) {
    ExpectErrorMessage("test/lambda/negative/semantic/io_grep_unknown_option.ls",
        "unknown option 'linez' for io.grep (S17.8.1)");
}

// FTX12: io.text_search takes io.grep's options only where they apply.
TEST_F(NegativeScriptTest, IoTextSearchUnknownLiteralOptionIsCompileError) {
    ExpectErrorMessage("test/lambda/negative/semantic/io_text_search_unknown_option.ls",
        "unknown option 'whole_line' for io.text_search (S17.8.1)");
}

// S12.3.2 / D7.2.2 (LR07-16): a dynamic call has no declaration to bind
// names against; both tiers had silently passed named arguments by position.
TEST_F(NegativeScriptTest, NamedArgumentsNeedStaticallyKnownCallee) {
    ExpectErrorMessage("test/lambda/negative/semantic/named_arg_dynamic_call.ls",
        "error[E212]");
}

// LR07-19: named arguments cannot leave out a required parameter, on a direct
// call or a method call; the tiers had split on the direct call, and the
// method call had bound its arguments by position.
TEST_F(NegativeScriptTest, NamedArgumentsCannotSkipRequiredParameter) {
    ExpectErrorMessage("test/lambda/negative/semantic/named_arg_skips_required.ls",
        "the named arguments leave out required parameter 'b'");
    ExpectErrorMessage("test/lambda/negative/semantic/named_arg_method_skips_required.ls",
        "the named arguments leave out required parameter 'b'");
}

TEST_F(NegativeScriptTest, RuledLedgerSyntaxAndArgumentBoundaries) {
    ExpectErrorMessage("test/lambda/negative/semantic/named_error_wrong_parameter.ls",
        "error from 'f' must be handled");
    ExpectErrorMessage("test/lambda/negative/semantic/pipe_body_not_callable.ls",
        "pipe body without a free `~` must be callable");
    ExpectErrorMessage("test/lambda/negative/runtime/pipe_body_bound_current.ls",
        "pipe target is not callable");
    ExpectErrorMessage("test/lambda/negative/semantic/raise_plain_return.ls",
        "raise requires a return contract that admits error");
    ExpectErrorMessage("test/lambda/negative/semantic/raise_value_error_return.ls",
        "error from 'bad' must be handled");
    ExpectErrorMessage("test/lambda/negative/semantic/named_argument_duplicate.ls",
        "parameter 'a' is supplied more than once");
    ExpectErrorMessage("test/lambda/negative/semantic/named_argument_duplicate_name.ls",
        "parameter 'a' is supplied more than once");
}


// S16.8.6v3: the open count is `T{n+}`, not regex's trailing comma. A habit
// that writes `{n,}` is told, rather than reading as an exact count.
TEST_F(NegativeScriptTest, RegexOpenCountNamesTheOpenSpelling) {
    ExpectErrorMessage("test/lambda/negative/semantic/occurrence_regex_open_count.ls",
        "write `T{n+}` for a run of n or more");
}

// Exclusivity face 3: a `var` place argument rooted at another `var`
// argument's base is a path-prefix overlap, rejected at whole-base
// granularity.
TEST_F(NegativeScriptTest, VarPathPrefixOverlapIsRejected) {
    ExpectErrorMessage("test/lambda/negative/semantic/var_path_prefix_overlap.ls",
        "overlaps another `var` parameter");
}

// Type error tests
TEST_F(NegativeScriptTest, TypeErrorFuncParam) {
    ExpectErrorWithoutCrash("test/lambda/negative/func_param_negative.ls");
}

// Undefined reference tests
TEST_F(NegativeScriptTest, UndefinedFunction) {
    ExpectErrorWithoutCrash("test/lambda/negative/undefined_function.ls");
}

TEST_F(NegativeScriptTest, UnresolvedValueNamesRejectOnEveryTierAndInRelaxedMode) {
    struct Case {
        const char* path;
        const char* diagnostics[3];
    };
    const Case cases[] = {
        {"test/lambda/negative/semantic/ledger_undefined_variable.ls", {
            "error[E202]: undefined name 'undefined_var'",
            "error[E202]: undefined name 'unknown_name'",
            "error[E202]: undefined name 'nonexistent_var'"}},
        {"test/lambda/negative/semantic/ledger_undefined_function.ls", {
            "error[E203]: undefined function 'nonexistent_function'",
            "error[E203]: undefined function 'pritn'",
            "error[E203]: undefined function 'greeet'"}},
    };
    const char* tiers[] = {"interp", "jit", "auto"};
    for (const Case& test : cases) {
        for (const char* tier : tiers) {
            ScriptResult result = run_lambda_script(test.path, false, tier);
            EXPECT_NE(result.exit_code, 0) << test.path << " tier=" << tier;
            for (const char* diagnostic : test.diagnostics) {
                EXPECT_NE(strstr(result.output.c_str(), diagnostic), nullptr)
                    << test.path << " tier=" << tier << "\n" << result.output;
            }
        }
        const char* args[] = {LAMBDA_EXE, "--no-log", "--static-warning", test.path, NULL};
        ShellOptions options = {0};
        options.merge_stderr = true;
        ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
        EXPECT_NE(result.exit_code, 0) << test.path;
        for (const char* diagnostic : test.diagnostics) {
            EXPECT_NE(result.stdout_buf ? strstr(result.stdout_buf, diagnostic) : nullptr, nullptr)
                << test.path << " with --static-warning";
        }
        shell_result_free(&result);
    }
}

TEST_F(NegativeScriptTest, FailedImportDoesNotHideOtherUnresolvedNames) {
    const char* tiers[] = {"interp", "jit", "auto"};
    for (const char* tier : tiers) {
        ScriptResult result = run_lambda_script(
            "test/lambda/negative/semantic/ledger_failed_import.ls", false, tier);
        EXPECT_NE(result.exit_code, 0) << tier;
        EXPECT_NE(strstr(result.output.c_str(), "error[E217]: failed to import"), nullptr)
            << tier << "\n" << result.output;
        EXPECT_NE(strstr(result.output.c_str(), "error[E202]: undefined name 'unrelated_unknown'"), nullptr)
            << tier << "\n" << result.output;
        EXPECT_EQ(strstr(result.output.c_str(), "error[E202]: undefined name 'missing'"), nullptr)
            << tier << "\n" << result.output;
    }
}

TEST_F(NegativeScriptTest, UndefinedPipeAndExpiredGroupBindingAreRejected) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/ledger_undefined_pipe.ls", false,
        "error[E202]: undefined name 'absent_pipe_target'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/ledger_group_scope.ls", false,
        "error[E202]: undefined name 'x'");
}

TEST_F(NegativeScriptTest, BatchReportsUnresolvedNameAsFailedScript) {
    const char* manifest = "temp/lr02_35_batch_manifest.txt";
    const char* script = "test/lambda/negative/semantic/ledger_undefined_variable.ls\n";
    ASSERT_EQ(write_binary_file(manifest, script, strlen(script)), 0);
    const char* args[] = {LAMBDA_EXE, "test-batch", "--no-log", "--timeout=10", NULL};
    ShellOptions options = {0};
    options.stdin_path = manifest;
    options.merge_stderr = true;
    options.timeout_ms = 15000;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    EXPECT_EQ(result.exit_code, 0);
    EXPECT_NE(result.stdout_buf ? strstr(result.stdout_buf, "BATCH_END 1") : nullptr, nullptr);
    EXPECT_NE(result.stdout_buf ? strstr(result.stdout_buf, "error[E202]: undefined name 'undefined_var'") : nullptr, nullptr);
    shell_result_free(&result);
    remove(manifest);
}

#ifndef _WIN32
TEST_F(NegativeScriptTest, BatchTimeoutRetiresInterruptedWorker) {
    char loop_path[128], next_path[128], manifest_path[128], manifest[384];
    int pid = (int)getpid();
    snprintf(loop_path, sizeof(loop_path), "temp/batch_timeout_loop_%d.ls", pid);
    snprintf(next_path, sizeof(next_path), "temp/batch_timeout_next_%d.ls", pid);
    snprintf(manifest_path, sizeof(manifest_path), "temp/batch_timeout_manifest_%d.txt", pid);
    const char* loop = "pn main() { while (true) { } }\n";
    const char* next = "1 + 1\n";
    ASSERT_EQ(write_binary_file(loop_path, loop, strlen(loop)), 0);
    ASSERT_EQ(write_binary_file(next_path, next, strlen(next)), 0);
    const char* first[] = {loop_path, "test/lambda/latex/test_tex_script_digest.ls"};
    for (int i = 0; i < 2; i++) {
        snprintf(manifest, sizeof(manifest), "%s%s\n%s\n", i == 0 ? "run " : "", first[i], next_path);
        ASSERT_EQ(write_binary_file(manifest_path, manifest, strlen(manifest)), 0);
        const char* args[] = {LAMBDA_EXE, "test-batch", "--no-log", "--timeout=1", NULL};
        const ShellEnvEntry env[] = {{"LAMBDA_EXEC_BACKEND", "jit"}, {NULL, NULL}};
        ShellOptions options = {};
        options.stdin_path = manifest_path;
        options.env = env;
        options.timeout_ms = 10000;
        ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
        EXPECT_EQ(result.exit_code, 124) << first[i];
        EXPECT_NE(result.stdout_buf ? strstr(result.stdout_buf, "BATCH_END 124") : nullptr, nullptr) << first[i];
        EXPECT_EQ(result.stdout_buf ? strstr(result.stdout_buf, next_path) : nullptr, nullptr) << first[i];
        EXPECT_NE(result.stderr_buf ? strstr(result.stderr_buf, "exceeded 1s limit") : nullptr, nullptr) << first[i];
        shell_result_free(&result);
    }
    remove(loop_path);
    remove(next_path);
    remove(manifest_path);
}
#endif

TEST_F(NegativeScriptTest, CallNonFunction) {
    ExpectErrorWithoutCrash("test/lambda/negative/call_non_function.ls");
}

TEST_F(NegativeScriptTest, InvalidTypeAnnotation) {
    ExpectErrorWithoutCrash("test/lambda/negative/invalid_type_annotation.ls");
}

TEST_F(NegativeScriptTest, ConceptualTypeNamesSuggestDefinedSyntax) {
    // `int64` is a concept spelling, not annotation syntax; the diagnostic must
    // point at `i64` and must not cascade an E201 "of type error" message.
    const char* script = "test/lambda/negative/semantic/type_alias_suggestion.ls";
    ScriptResult result = run_lambda_script(script);
    EXPECT_NE(result.exit_code, 0) << "Expected script to fail: " << script;
    EXPECT_NE(strstr(result.output.c_str(),
        "unknown type 'int64'; did you mean 'i64'?"), nullptr)
        << "Expected alias suggestion for: " << script
        << "\nOutput: " << result.output;
    // assert on the diagnostic code, not prose — source-context lines echo the
    // script text, so a prose substring can false-match a comment.
    EXPECT_EQ(strstr(result.output.c_str(), "error[E201]"), nullptr)
        << "Unresolved annotation must not cascade an E201 boundary error"
        << "\nOutput: " << result.output;
}

TEST_F(NegativeScriptTest, StaticWarningFlagDowngradesSemanticErrorsAndRuns) {
    // --static-warning (relaxed mode, SI3v2/TI6): the same script that is a
    // static error by default must run to completion, with the diagnostic
    // reported as warning[E…] instead of error[E…].
    const char* script = "test/lambda/negative/semantic/type_alias_suggestion.ls";
    ScriptResult result;
    const char* args[] = {LAMBDA_EXE, "run", "--no-log", "--static-warning",
        script, NULL};
    ShellOptions options = {0};
    options.merge_stderr = true;
    ShellResult shell_result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    if (shell_result.stdout_buf) {
        result.output.assign(shell_result.stdout_buf, shell_result.stdout_len);
    }
    result.exit_code = shell_result.exit_code;
    shell_result_free(&shell_result);

    EXPECT_EQ(result.exit_code, 0)
        << "Relaxed mode must run the script\nOutput: " << result.output;
    EXPECT_NE(strstr(result.output.c_str(),
        "warning[E204]: unknown type 'int64'; did you mean 'i64'?"), nullptr)
        << "Diagnostic must appear as a warning\nOutput: " << result.output;
    EXPECT_EQ(strstr(result.output.c_str(), "error[E204]"), nullptr)
        << "Diagnostic must not appear as an error\nOutput: " << result.output;
    EXPECT_NE(strstr(result.output.c_str(), "1"), nullptr)
        << "Script body must have produced its result\nOutput: " << result.output;
}

TEST_F(NegativeScriptTest, StaticAnnotatedDeclarationsRejectKnownMismatches) {
    ExpectErrorMessage("test/lambda/negative/type_enforcement_declaration.ls",
        "cannot initialize 'wrong_scalar' of type int with string");
}

TEST_F(NegativeScriptTest, StaticUnionContractsDisplayTheirFullExpectedType) {
    ExpectErrorMessage("test/lambda/negative/semantic/type_enforcement_union_diagnostic.ls",
        "cannot initialize 'wrong_union' of type int | string with bool");
}

// S11.1.5 / S12.1.4v2(3): a known wrong colour is rejected at compile time;
// a colour known only at run time is rejected at the parameter boundary.
TEST_F(NegativeScriptTest, FunctionColourMismatchIsRejectedStatically) {
    ExpectErrorMessage("test/lambda/negative/semantic/fn_pn_colour_mismatch.ls",
        "error[E207]: argument 1 expected fn, got pn");
    ExpectErrorMessage("test/lambda/negative/semantic/fn_pn_colour_mismatch.ls",
        "error[E207]: argument 1 expected pn, got fn");
}

TEST_F(NegativeScriptTest, ElementConstructionRejectsProceduresInsidePn) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/element_calls_pn.ls", true,
        "error[E224]");
    const char* args[] = {LAMBDA_EXE, "--emit-ast-dump",
        "test/lambda/negative/semantic/element_calls_pn.ls", nullptr};
    ShellOptions options = {};
    options.timeout_ms = 10000;
    ShellResult dumped = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    EXPECT_NE(dumped.exit_code, 0);
    EXPECT_FALSE(dumped.timed_out);
    EXPECT_NE(strstr(dumped.stderr_buf ? dumped.stderr_buf : "", "error[E224]"), nullptr);
    shell_result_free(&dumped);
}

TEST_F(NegativeScriptTest, ElementConstructionGuardsDynamicProcedures) {
    static const char* const scripts[] = {
        "test/lambda/negative/runtime/element_dynamic_content_pn.ls",
        "test/lambda/negative/runtime/element_dynamic_attribute_pn.ls",
        "test/lambda/negative/runtime/element_polymorphic_pn.ls",
    };
    for (const char* script : scripts) {
        ExpectRejectedOnEveryTier(script, true,
            "error[E224]: cannot call a procedure (pn) from a function (fn): load_parts");
    }
}

TEST_F(NegativeScriptTest, FunctionColourMismatchIsRejectedAtRuntime) {
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/fn_pn_colour_mismatch.ls",
        "expected fn, got pn logsq");
}

TEST_F(NegativeScriptTest, DomMemberCallsPreserveProcedureColour) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/dom_member_calls_pn.ls", true,
        "error[E224]: cannot call a procedure (pn) from a function (fn): set_attribute");
}

// S12.1.4v2: a `function` call that is statically a `pn` call is rejected in
// `fn` context, and a `function` body is checked as an `fn` body.
TEST_F(NegativeScriptTest, FunctionDeclarationColourIsCheckedStatically) {
    ExpectErrorMessage("test/lambda/negative/semantic/function_colour_static.ls",
        "error[E224]: passing a procedure (pn) to parameter 'f' makes this call of "
        "'apply_all' a pn call, which a function (fn) cannot make");
    ExpectErrorMessage("test/lambda/negative/semantic/function_body_is_fn.ls",
        "error[E224]: 'logsq' is a procedure (pn) and cannot be called from a function (fn)");
}

TEST_F(NegativeScriptTest, LocalStatementsAtModuleScopeReportE224WithoutCascade) {
    const char* script = "test/lambda/negative/semantic/proc_stam_outside_pn.ls";
    ScriptResult result = run_lambda_script(script);

    EXPECT_NE(result.exit_code, 0) << "Expected script to fail: " << script;

    // every procedural-only statement at module scope reports, and reports as E224
    for (const char* subject : {"`var`", "assignment", "`while`",
                                "`break`", "`continue`", "`return`"}) {
        std::string expected = std::string("error[E224]: ") + subject
            + " is only allowed inside a callable (fn or pn)";
        EXPECT_NE(result.output.find(expected), std::string::npos)
            << "Missing diagnostic: " << expected << "\nOutput: " << result.output;
    }

    // the guards must record a semantic error, not just log one: with error_count still 0 the
    // build looked clean and MIR ran against the AST hole left by the refused binding, inventing
    // follow-on errors about the very name the guard declined to create.
    EXPECT_EQ(result.output.find("undefined variable"), std::string::npos)
        << "Cascade from holey AST reached MIR:\n" << result.output;
}

TEST_F(NegativeScriptTest, TypeValuedOrExplainsTheUnionOperator) {
    ExpectErrorMessage("test/lambda/negative/semantic/type_valued_or.ls",
        "operator `or` cannot combine type values; use `|` to form a union type");
}

TEST_F(NegativeScriptTest, DynamicFractionalDecimalRejectsIntegerBoundary) {
    ScriptResult result = run_lambda_script(
        "test/lambda/negative/runtime/type_enforcement_dynamic_declaration.ls", true);
    EXPECT_NE(result.exit_code, 0);
    EXPECT_NE(strstr(result.output.c_str(),
        "type check at declaration 'value' failed: expected int, got decimal"), nullptr)
        << result.output;
}

TEST_F(NegativeScriptTest, TypeEnforcementRuntimeNegativeGoldensPinDiagnostics) {
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/computed_key_non_name.ls",
        "error[E201]: computed map key must evaluate to string or symbol");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/type_enforcement_array_write.ls",
        "error[E201]: type check at typed array element assignment failed: expected int, got string 'not an integer'");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/type_enforcement_nested_array_write.ls",
        "error[E201]: type check at typed nested array assignment failed: expected Variable, got map; validator at .value: Required field 'value' is missing from object");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/type_enforcement_ndim_array_write.ls",
        "error[E201]: type check at typed multi-dimensional array assignment failed: expected int, got string 'not an integer'");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/type_enforcement_mask_array_write.ls",
        "error[E201]: type check at typed array mask assignment failed: expected u8, got int 300");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/type_enforcement_dynamic_arity.ls",
        "error[E206]: fn_call_into: function 'add' expects 2 arguments, got 1");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/type_enforcement_dynamic_declaration.ls",
        "error[E201]: type check at declaration 'value' failed: expected int, got decimal");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/type_enforcement_dynamic_map.ls",
        "error[E201]: type check at declaration 'person' failed: expected Person, got map; validator at .age: Expected type 'int', but got 'string'");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/type_enforcement_dynamic_parameter.ls",
        "error[E201]: type check at argument 1 of accept failed: expected int, got string 'not an integer'");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/type_enforcement_dynamic_return.ls",
        "error[E201]: type check at function return failed: expected int, got string 'not an integer'");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/type_enforcement_map_write.ls",
        "error[E201]: type check at typed map member assignment failed: expected int, got string 'very old'");
}

TEST_F(NegativeScriptTest, RequiredLiteralFieldRejectsNullOnEveryTier) {
    // T29-2 (D4.2.6, S11.4.10): the JIT's shaped-literal path accepted null in
    // a required field while the interpreter rejected it, so every tier is
    // pinned here. The site label differs by tier (field vs declaration); the
    // outcome may not: E201 is retained instead of admitting an invalid record.
    const char* scripts[] = {
        "test/lambda/negative/runtime/typed_literal_required_array_null.ls",
        "test/lambda/negative/runtime/typed_literal_required_dynamic_null.ls",
        // Tune29 §19.1 item 2: the field-carrier admission keeps null rejected
        "test/lambda/negative/runtime/typed_array_field_missing_carrier.ls",
    };
    for (const char* script : scripts) {
        ExpectRejectedOnEveryTier(script, true, "error[E201]");
    }
}

// S11.4.1v3 (J1/J2): a crossing the checker only deferred is decided by the
// runtime check on every tier. The JIT read a literal as `null` against a
// nullable contract and skipped a scalar crossing `int[]?`, binding `5` in
// both scripts while T0 raised E201.
TEST_F(NegativeScriptTest, DeferredBoundariesRejectOnEveryTier) {
    const char* scripts[] = {
        "test/lambda/negative/runtime/deferred_boundary_literal_union.ls",
        "test/lambda/negative/runtime/deferred_boundary_scalar_opt_array.ls",
    };
    for (const char* script : scripts) {
        ExpectRejectedOnEveryTier(script, false,
            "error[E201]: type check at declaration 'w' failed");
    }
}

// S7.1.1v3/S7.10.5v3 + S7.7.4: `math.sqrt(null)` is null, so the sum is null,
// and the declared `float` accumulator rejects it on every tier, naming the
// binding. The JIT's native libm call read the null lane as NaN and the
// interpreter reported the binding only as "declared assignment binding".
TEST_F(NegativeScriptTest, NullNumericReassignmentRejectsOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/null_numeric_reassign_float.ls",
        true, "error[E201]: type check at assignment to 'total' failed: expected float, got null");
}

// S11.1.1v3: rank is part of an array type. `int[]` admitted a 2-D reshape
// because its flat leaf lane holds ints; the runtime check now presents its
// rows, on every tier.
TEST_F(NegativeScriptTest, FlatArrayContractRejectsNdArrayOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/array_rank_flat_contract.ls",
        false, "error[E201]: type check at declaration 'e' failed: expected int[]");
}

// S11.1.1v3 on the element-wise path: a contract with no exact packed lane now
// admits a view or an N-D array by presenting its elements, and a matrix's
// elements are its rows -- so `number[]` still rejects one, on every tier.
TEST_F(NegativeScriptTest, NonLaneArrayContractRejectsNdArrayOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/array_rank_view_contract.ls",
        false, "error[E201]: type check at declaration 'e' failed: expected number[]");
}

// S11.1.1v3: `T[n]` is `T[]` with a fixed length, per axis (`int[2][3]` is
// three arrays of two). Once S11.1.6v2 made a counted bracket an array layer,
// the admission fast paths proved it from lane and rank alone, so a wrong
// length on any axis -- flat, a nested row, a packed shape -- was admitted.
// S11.4.5 / S11.4.1v3 (LR03-11): a sized-int boundary admits by value on every
// tier. T0 coerced (-1 into `u8` was 255, 300 into `i8` was 44); the JIT's
// rejections named the contract "num_sized", and its u32 lane gave none.
TEST_F(NegativeScriptTest, SizedIntParameterAdmitsByValueOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/sized_admission_param.ls",
        false, "failed: expected u8, got int -1");
}

TEST_F(NegativeScriptTest, SizedIntDeclarationAdmitsByValueOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/sized_admission_declaration.ls",
        false, "error[E201]: type check at declaration 'x' failed: expected i8, got int 300");
}

TEST_F(NegativeScriptTest, NativeU32LaneRejectionReportsOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/sized_admission_u32_lane.ls",
        false, "error[E201]: type check at declaration 'x' failed: expected u32, got int -1");
}

TEST_F(NegativeScriptTest, U64DeclarationAdmitsByValueOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/sized_admission_u64.ls",
        false, "error[E201]: type check at declaration 'a' failed: expected u64, got int -1");
}

// S11.2.1 (LR03-11): a literal type admits its one value. An integer literal
// union admitted any int on both tiers, and the static relation proved a
// string argument against `"a"` by TypeId, so the JIT dropped its check.
TEST_F(NegativeScriptTest, IntegerLiteralUnionAdmitsItsValuesOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/literal_admission_union.ls",
        false, "failed: expected 1 | 2, got int 3");
}

TEST_F(NegativeScriptTest, StringLiteralParameterKeepsItsCheckOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/literal_admission_string_param.ls",
        false, "failed: expected \"a\", got string 'c'");
}

// S11.2.1 / S11.4.1v3 (LR07-38): a one-value numeric literal contract names a
// value on the int or float carrier. The JIT took a native lane as its proof,
// so declarations and arguments bound the wrong number there.
TEST_F(NegativeScriptTest, IntLiteralDeclarationChecksItsValueOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/literal_admission_int_declaration.ls",
        false, "failed: expected 1, got int 2");
}

TEST_F(NegativeScriptTest, FloatLiteralDeclarationChecksItsValueOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/literal_admission_float_declaration.ls",
        false, "failed: expected 2.5, got float 1.5");
}

TEST_F(NegativeScriptTest, IntLiteralParameterChecksItsValueOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/literal_admission_int_param.ls",
        false, "failed: expected 1, got int 2");
}

// S11.2.1 (LR03-31): `true` in type position is the singleton {true}.
TEST_F(NegativeScriptTest, BoolLiteralDeclarationChecksItsValueOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/literal_admission_bool_declaration.ls",
        false, "failed: expected true, got bool false");
}

// S11.1.3 (LR03-14, LR03-18): a range type admits its members only. It wore
// the range VALUE tag (D4.1.1), so a range-typed parameter rejected every
// int statically while the JIT admitted a range value, and a range-typed map
// field read its int as a pointer.
TEST_F(NegativeScriptTest, RangeParameterRejectsNonMemberOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/range_admission_param.ls",
        false, "failed: expected 1 to 5, got int 9");
}

TEST_F(NegativeScriptTest, RangeParameterRejectsRangeValueOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/range_admission_range_value.ls",
        false, "failed: expected 1 to 5, got range");
}

TEST_F(NegativeScriptTest, RangeMapFieldRejectsNonMemberOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/range_admission_field.ls",
        false, "validator at .a: Expected type '1 to 5', but got 'int'");
}

TEST_F(NegativeScriptTest, CharacterRangeRejectsNonMemberOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/range_admission_char.ls",
        false, "failed: expected \"a\" to \"e\", got string 'z'");
}

TEST_F(NegativeScriptTest, RangeValueArgumentIsStaticError) {
    ExpectErrorMessage("test/lambda/negative/semantic/range_argument_static.ls",
        "argument 1 expected 1 to 5, got range");
}

// S11.4.10, S11.4.1v3 (LR03-20): an object literal admits each field against
// its declared contract. Construction stored any value unchecked, so a string's
// pointer read back from an int field and a range field took any int.
TEST_F(NegativeScriptTest, ObjectRangeFieldRejectsNonMemberOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/object_field_range.ls",
        false, "type check at field 'a' of Obj failed: expected 1 to 5, got int 9");
}

TEST_F(NegativeScriptTest, ObjectFieldChecksDynamicValueOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/object_field_dynamic.ls",
        false, "type check at field 'a' of Obj failed: expected int, got string 'x'");
}

TEST_F(NegativeScriptTest, ObjectSpreadFieldIsAdmittedOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/object_field_spread.ls",
        false, "type check at field 'a' of Pair failed: expected int, got string 'no'");
}

TEST_F(NegativeScriptTest, ObjectFieldMismatchIsStaticError) {
    ExpectErrorMessage("test/lambda/negative/semantic/object_field_static.ls",
        "field 'a' of object 'Obj' expects int, but got string");
}

TEST_F(NegativeScriptTest, ObjectMissingRequiredFieldIsStaticError) {
    ExpectErrorMessage("test/lambda/negative/semantic/object_field_missing.ls",
        "object 'Obj' is missing required field 'a'");
}

TEST_F(NegativeScriptTest, CountedArrayContractRejectsWrongLengthOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/array_count_flat_contract.ls",
        false, "error[E201]: type check at declaration 'a' failed: expected int[3]");
}

TEST_F(NegativeScriptTest, CountedArrayContractRejectsWrongInnerAxisOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/array_count_nested_contract.ls",
        false, "error[E201]: type check at declaration 'g' failed: expected int[2][3]");
}

TEST_F(NegativeScriptTest, CountedArrayContractRejectsWrongNdShapeOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/array_count_ndim_contract.ls",
        false, "error[E201]: type check at declaration 'm' failed: expected int[2][3]");
}

// D4.3.3: a push changes a counted array's length without a boundary, so the
// next `int[3]` boundary re-checks it. The JIT elided the check for a binding
// declared with that contract, and the interned certificate stayed valid.
TEST_F(NegativeScriptTest, CountedArrayContractRechecksResizedBindingOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/array_count_resized_binding.ls",
        true, "failed: expected int[3], got array[num]; validator: Array has 4 elements");
}

TEST_F(NegativeScriptTest, InputSchemaUsesTheSharedTypedBoundary) {
    ScriptResult result = run_lambda_script(
        "test/lambda/negative/runtime/type_enforce_input_schema.ls", true);
    EXPECT_NE(result.exit_code, 0);
    EXPECT_NE(strstr(result.output.c_str(),
        "type check at input schema failed: expected Person, got map"), nullptr)
        << result.output;
    EXPECT_NE(strstr(result.output.c_str(), "validator at .age"), nullptr)
        << result.output;
}

// S11.4.1v3/S16.9.8: schema imports resolve relative to the schema file and
// preserve the imported contract, rather than dereferencing a null Runtime.
TEST(ValidatorCliImports, RelativeTypesAdmitAndRejectDataOnEveryTier) {
    const char* files[] = {"test/lambda/validator/ledger_import_valid.json",
        "test/lambda/validator/ledger_import_invalid.json"};
    for (const char* tier : {"interp", "jit", "auto"}) {
        for (int index = 0; index < 2; index++) {
            const char* args[] = {LAMBDA_EXE, "validate", files[index], "-s",
                "test/lambda/validator/schema_ledger_import.ls", NULL};
            const ShellEnvEntry env[] = {{"LAMBDA_EXEC_BACKEND", tier}, {NULL, NULL}};
            ShellOptions options = {};
            options.env = env;
            options.timeout_ms = 15000;
            ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
            EXPECT_EQ(result.exit_code, index == 0 ? 0 : 1) << tier;
            EXPECT_FALSE(result.timed_out);
            ASSERT_NE(result.stdout_buf, nullptr);
            EXPECT_NE(strstr(result.stdout_buf, index == 0 ? "Validation successful"
                : "Expected type 'int', but got 'string'"), nullptr) << result.stdout_buf;
            shell_result_free(&result);
        }
    }
}

TEST_F(NegativeScriptTest, StaticNamedMapLiteralFieldsAreCheckedBeforeLayoutAdoption) {
    ExpectErrorMessage("test/lambda/negative/type_enforcement_declaration.ls",
        "field 'age' of 'wrong_field' expects int, but got string");
}

TEST_F(NegativeScriptTest, StaticAnnotatedDeclarationsRejectNull) {
    ExpectErrorMessage("test/lambda/negative/type_enforcement_declaration.ls",
        "cannot initialize 'wrong_null' of type int with null");
}

TEST_F(NegativeScriptTest, StaticDeclaredReturnsRejectKnownMismatches) {
    ExpectErrorMessage("test/lambda/negative/type_enforcement_declaration.ls",
        "function 'wrong_return' body returns type string, declared return type int");
}

// S11.1.7: `none` admits no value, so a known value never crosses into it.
// An unknown one is left to the runtime check (test/lambda/type_none.ls).
TEST_F(NegativeScriptTest, StaticNoneDeclarationRejectsKnownValue) {
    ExpectErrorMessage("test/lambda/negative/semantic/none_type_rejections.ls",
        "cannot initialize 'wrong_none' of type none with int");
}

TEST_F(NegativeScriptTest, StaticNoneReturnRejectsKnownBody) {
    ExpectErrorMessage("test/lambda/negative/semantic/none_type_rejections.ls",
        "function 'none_return' body returns type string, declared return type none");
}

// S11.1.7 + S16.10.1v2: `none` is a base-type word, barred as a binding name.
TEST_F(NegativeScriptTest, NoneIsBarredAsBindingName) {
    ExpectErrorMessage("test/lambda/negative/semantic/none_binding_barred.ls",
        "'none' is a reserved keyword and cannot be used as a name");
}

TEST_F(NegativeScriptTest, StaticTypedMapWritesRejectKnownMismatches) {
    ExpectErrorMessage("test/lambda/negative/type_enforcement_declaration.ls",
        "cannot assign string to typed map member of type int");
}

TEST_F(NegativeScriptTest, StaticBracketTypedMapWritesRejectKnownMismatches) {
    ExpectErrorMessage("test/lambda/negative/semantic/type_enforcement_bracket_map_write.ls",
        "cannot assign string to typed map member of type int");
}

TEST_F(NegativeScriptTest, StaticArityMismatchIsRejected) {
    ExpectErrorMessage("test/lambda/negative/semantic/wrong_arg_count.ls",
        "function expects 2 arguments, got 1");
}

// S12.3.6 makes optional parameters the sanctioned alternative to overloading,
// so the accepted arity is a range whenever one exists. Reporting only the
// required count understated it in both directions.
// A map key is a symbol, not a string. The brace resolver reads `{"k": 1}` by
// interior and used to fall through to a block, failing at the `:` with a bare
// "expected an expression".
TEST_F(NegativeScriptTest, DoubleQuotedMapKeyNamesTheRule) {
    ExpectErrorMessage("test/lambda/negative/syntax/map_key_double_quoted.ls",
        "a map key is a symbol, not a string");
}

// S16.9.3: `;` separates content items, so it cannot open element content.
// The generic "expected an expression" sent a real user to conclude the grammar
// was whitespace-sensitive; the diagnostic must name the rule.
TEST_F(NegativeScriptTest, ElementSemicolonCannotOpenContent) {
    ExpectErrorMessage("test/lambda/negative/syntax/element_semicolon_opens_content.ls",
        "';' cannot open element content");
}

// S16.9.3: element types take the literal's delimiters; the type-pattern
// parser used to swallow the retired `;` divider.
TEST_F(NegativeScriptTest, ElementTypeRejectsSemicolon) {
    ExpectErrorMessage("test/lambda/negative/syntax/element_type_semicolon.ls",
        "';' only separates statements; an element pattern takes ','");
}

// LR02-9: a `&`/`!` contract must be rejected on a non-conforming value AND
// named in the diagnostic — it used to print the bare word "type".
TEST_F(NegativeScriptTest, TypeSetOperatorContractIsNamed) {
    ExpectErrorMessage("test/lambda/negative/semantic/type_set_operator_mismatch.ls",
        "cannot initialize 'a' of type int & string with int");
}

// Deferred admission reports the caller's source, including T0 parameter checks.
TEST_F(NegativeScriptTest, DeferredParameterErrorKeepsTheCallerSite) {
    ExpectErrorMessage("test/lambda/negative/runtime/ledger_parameter_site.ls",
        "ledger_parameter_site.ls:3:9: error[E201]");
}

// S7.7.2v2/S7.7.4v2/S7.7.6v2: local outcomes continue; container stores keep
// their existing containment and report any partial mutation.
TEST_F(NegativeScriptTest, DeferredBindingsContinueAndContainerStoresKeepContainment) {
    const char* tiers[] = {"interp", "jit", "auto"};
    for (const char* tier : tiers) {
        ScriptResult result = run_lambda_script("test/lambda/proc/ledger_containment.ls", true, tier);
        ASSERT_EQ(result.exit_code, 0) << "tier=" << tier << "\n" << result.output;
        EXPECT_EQ(strstr(result.output.c_str(), "failed reassignment to 'n'"), nullptr)
            << "tier=" << tier << "\n" << result.output;
        EXPECT_NE(strstr(result.output.c_str(), "\n[\"assignment continued\", true]"), nullptr)
            << "tier=" << tier << "\n" << result.output;
        EXPECT_NE(strstr(result.output.c_str(), "\nchild completed\n"), nullptr)
            << "tier=" << tier << "\n" << result.output;
        EXPECT_NE(strstr(result.output.c_str(),
            "failed container store through 'a'; 1 following statement(s) skipped; container may retain partial state"),
            nullptr) << "tier=" << tier << "\n" << result.output;
        EXPECT_EQ(strstr(result.output.c_str(), "\nunreachable"), nullptr)
            << "tier=" << tier << "\n" << result.output;
    }
}

// S7.11.1v2: even an unused overflowing call abandons its boundary.
TEST_F(NegativeScriptTest, UnusedRecursionExhaustionFaultsOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/ledger_stack_fault_unused.ls",
        true, "error[E308]: Stack overflow");
}

// S16.9.5: field absence and value nullability are separate contracts.
TEST_F(NegativeScriptTest, OptionalAndNullableFieldsRemainDistinct) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/optional_field_null.ls",
        false, "expects int, but got null");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/nullable_field_missing.ls",
        false, "missing required field 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/optional_open_boundary.ls",
        false, "validator at .opt: Expected type 'int', but got 'string'");
}

TEST_F(NegativeScriptTest, ReservedWordsCannotBecomeUnresolvedValues) {
    const char* cases[] = {"view", "edit", "state", "apply"};
    for (const char* word : cases) {
        char path[160];
        snprintf(path, sizeof(path), "test/lambda/negative/syntax/reserved_value_%s.ls", word);
        ExpectErrorMessage(path, "error[E100]");
    }
}

// Known registry names must fail arity admission before either tier runs.
TEST_F(NegativeScriptTest, BuiltinArityMismatchIsRejected) {
    const char* cases[] = {"len", "range", "sort", "pipe", "qualified"};
    for (const char* name : cases) {
        char path[160];
        snprintf(path, sizeof(path), "test/lambda/negative/semantic/builtin_arity_%s.ls", name);
        SCOPED_TRACE(path);
        ExpectErrorMessage(path, "error[E206]");
        ExpectErrorMessage(path, "does not accept");
    }
}

TEST_F(NegativeScriptTest, OptionalParamArityReportsARange) {
    ExpectErrorMessage("test/lambda/negative/semantic/wrong_arg_count_optional.ls",
        "function expects 1 to 2 arguments, got 3");
}

// S12.1.2: assignment, `var`, `while` and `break` belong to procedures; outside
// a `pn` each is E224, and the rejection must not cascade into a crash.
TEST_F(NegativeScriptTest, ReassignAtModuleScopeReportsE224) {
    ExpectErrorMessage("test/lambda/negative/semantic/immutable_reassign.ls",
        "error[E224]: assignment is only allowed inside a callable (fn or pn)");
}

TEST_F(NegativeScriptTest, EscapingProcedureAliasesKeepImmutableCaptures) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_capture_variadic_escape.ls", false,
        "cannot mutate captured binding 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_capture_alias_escape.ls", false,
        "cannot mutate captured binding 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_capture_unknown_escape.ls", false,
        "cannot mutate captured binding 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_capture_transitive_escape.ls", false,
        "cannot mutate captured binding 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_capture_pure_barrier.ls", false,
        "cannot mutate captured binding 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_capture_cycle.ls", false,
        "cannot mutate captured binding 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_capture_parent_escape.ls", false,
        "cannot mutate captured binding 'value'");
}

TEST_F(NegativeScriptTest, DecompositionPreservesMutabilityAndEscapePermissions) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_decomposition_escape.ls", false,
        "cannot mutate captured binding 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_decomposition_named_escape.ls", false,
        "cannot mutate captured binding 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_decomposition_pure_capture.ls", false,
        "cannot mutate captured binding 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/fn_local_decomposition_immutable.ls", false,
        "cannot assign to let binding 'a'");
}

TEST_F(NegativeScriptTest, FunctionLocalStatePreservesOwnershipAndEffects) {
    ExpectErrorMessage("test/lambda/negative/semantic/fn_local_outer_write.ls",
        "cannot mutate captured binding 'value' from a function (fn)");
    ExpectErrorMessage("test/lambda/negative/semantic/fn_local_outer_member_write.ls",
        "cannot mutate captured binding 'value' from a function (fn)");
    ExpectErrorMessage("test/lambda/negative/semantic/fn_local_pn_call.ls",
        "cannot be called from a function (fn)");
    ExpectErrorMessage("test/lambda/negative/semantic/fn_local_break_scope.ls",
        "requires an enclosing loop in the same callable");
    ExpectErrorMessage("test/lambda/negative/semantic/fn_local_var_param.ls",
        "a function (fn) cannot have a var parameter");
    ExpectErrorMessage("test/lambda/negative/semantic/fn_local_comprehension_write.ls",
        "a functional comprehension cannot mutate enclosing binding 'total'");
    ExpectErrorMessage("test/lambda/negative/semantic/fn_local_capture_escape.ls",
        "cannot mutate captured binding 'value'");
    ExpectErrorMessage("test/lambda/negative/semantic/fn_local_capture_member_escape.ls",
        "cannot mutate captured binding 'value'");
    ExpectRuntimeErrorMessage("test/lambda/negative/runtime/fn_local_dynamic_pn.ls",
        "cannot call a procedure (pn) from a function (fn)");
}

// S7.5.1: a fallible call must be acknowledged with `^`, a handler or `or`.
TEST_F(NegativeScriptTest, UnacknowledgedFallibleCallIsE228) {
    ExpectErrorMessage("test/lambda/negative/semantic/unhandled_error.ls",
        "error[E228]: error from 'risky' must be handled");
}

// a module importing itself fails with a diagnostic instead of recursing
TEST_F(NegativeScriptTest, SelfImportIsCircularE217) {
    ExpectErrorMessage("test/lambda/negative/semantic/circular_import.ls",
        "Circular import detected");
    ExpectErrorMessage("test/lambda/negative/semantic/circular_import.ls",
        "error[E217]");
}

// S7.11.4: unbounded mutual recursion is a contained E308 fault, never a crash
TEST_F(NegativeScriptTest, MutualRecursionOverflowIsE308) {
    ExpectErrorMessage("test/lambda/negative/runtime/stack_overflow_mutual.ls",
        "error[E308]: Stack overflow");
}

TEST_F(NegativeScriptTest, TailArgumentErrorRetainsItsLocalJoinOnEveryTier) {
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/tco_argument_error_join.ls", false,
        "error[E318]: tail argument rejected");
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/tco_argument_error_destination.ls", false,
        "failed: expected string, got int 1");
}

// S7.7.2: a typed declaration rejects a non-conforming initializer at the binding
TEST_F(NegativeScriptTest, TypedArrayDeclarationRejectsWrongElement) {
    ExpectErrorMessage("test/lambda/negative/runtime/typed_array_type_error.ls",
        "error[E201]: type check at declaration 'arr' failed");
}

// S16.9.8: a bare root is a package name, never a file path. `test` names no
// package, so the import is E216 even though test/benchmark/richards2_core.ls
// exists relative to the working directory.
TEST_F(NegativeScriptTest, BareImportRootMustNameAPackage) {
    ExpectErrorMessage("test/lambda/negative/semantic/import_unknown_package.ls",
        "error[E216]");
    ExpectErrorMessage("test/lambda/negative/semantic/import_unknown_package.ls",
        "no package 'test' for import 'test.benchmark.richards2_core'");
}

TEST_F(NegativeScriptTest, ImportParseErrorBlocksExecution) {
    ScriptResult result = run_lambda_script("test/lambda/negative/import_parse_error_driver.ls");

    EXPECT_NE(result.exit_code, 0);
    EXPECT_NE(strstr(result.output.c_str(), "error[E217]"), nullptr)
        << "Expected import failure diagnostic.\nOutput: " << result.output;
    EXPECT_EQ(strstr(result.output.c_str(), "\"DRIVER_RAN\""), nullptr)
        << "Importer executed after imported module parse failure.\nOutput: " << result.output;
}

// D9.3.2 (LR07-17): a module whose init ends in an ordinary error never
// becomes importable. The JIT had dropped the init result and run the importer
// against the module's half-set slots.
TEST_F(NegativeScriptTest, ImportInitErrorBlocksExecution) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (const char* tier : tiers) {
        ScriptResult result = run_lambda_script(
            "test/lambda/negative/import_init_error_driver.ls", false, tier);
        EXPECT_NE(result.exit_code, 0) << "tier=" << tier;
        EXPECT_NE(strstr(result.output.c_str(), "error[E201]"), nullptr)
            << "tier=" << tier << "\nOutput: " << result.output;
        EXPECT_EQ(strstr(result.output.c_str(), "DRIVER_RAN"), nullptr)
            << "Importer executed after its module's init failed, tier=" << tier
            << "\nOutput: " << result.output;
    }
}

//==============================================================================
// Categorized Negative Tests - Organized by error category
//==============================================================================

// --- Syntax Error Tests (1xx) ---

TEST_F(NegativeScriptTest, SyntaxError_UnterminatedString) {
    ExpectErrorWithoutCrash("test/lambda/negative/syntax/unterminated_string.ls");
}

TEST_F(NegativeScriptTest, SyntaxError_MissingParen) {
    ExpectErrorWithoutCrash("test/lambda/negative/syntax/missing_paren.ls");
}

TEST_F(NegativeScriptTest, SyntaxError_MissingBrace) {
    ExpectErrorWithoutCrash("test/lambda/negative/syntax/missing_brace.ls");
}

TEST_F(NegativeScriptTest, SyntaxError_InvalidNumber) {
    ExpectErrorWithoutCrash("test/lambda/negative/syntax/invalid_number.ls");
}

TEST_F(NegativeScriptTest, SyntaxError_OversizedIntegerLiteral) {
    ExpectErrorCode("test/lambda/negative/syntax/oversized_integer_literal.ls", "error[E108]");
}

TEST_F(NegativeScriptTest, SyntaxError_PathDotBeforeIndex) {
    ExpectErrorCode("test/lambda/negative/syntax/path_dot_before_index.ls", "error[E100]");
}

TEST_F(NegativeScriptTest, SyntaxError_PathRelativeDotBeforeIndex) {
    ExpectErrorCode("test/lambda/negative/syntax/path_rel_dot_before_index.ls", "error[E100]");
}

TEST_F(NegativeScriptTest, SyntaxError_PathTrailingDot) {
    ExpectErrorCode("test/lambda/negative/syntax/path_trailing_dot.ls", "error[E100]");
}

TEST_F(NegativeScriptTest, SyntaxError_PathRetiredRooted) {
    ExpectErrorCode("test/lambda/negative/syntax/path_retired_rooted.ls", "error[E100]");
}

TEST_F(NegativeScriptTest, SyntaxError_LetOutsideList) {
    ExpectErrorCode("test/lambda/negative/syntax/let_outside_list.ls", "error[E100]");
    ExpectErrorMessage("test/lambda/negative/syntax/let_outside_list.ls",
        "'let' binds as an expression only inside a parenthesized list");
}

TEST_F(NegativeScriptTest, SyntaxError_WhereFilterNamesPipeFilter) {
    // S10.3.1v3: the retired infix `where` points at the filter stage `|:`
    ExpectErrorMessage("test/lambda/negative/syntax/where_filter_retired.ls",
        "error[E100]: 'where' is not a filter operator; write '|:'");
}

TEST_F(NegativeScriptTest, SyntaxError_PipeFilterGluedToArmColon) {
    // S10.1.6: longest match lexes `|:` in `case int |: …`, which stays an error
    ExpectErrorMessage("test/lambda/negative/syntax/pipe_filter_glued_case.ls",
        "error[E100]: expected ':' or '{' after match arm");
}

TEST_F(NegativeScriptTest, SemanticError_FilterBodyWithoutCurrentItem) {
    // S10.1.6: a `|:` body must mention `~`; `|>` would read it as application
    ExpectErrorMessage("test/lambda/negative/semantic/filter_body_no_current.ls",
        "error[E238]: filter body must mention `~`");
}

TEST_F(NegativeScriptTest, SemanticError_ContextRootDoesNotBindFilterItem) {
    // S2.4.8 roots are independent of the current item required by S10.1.6v2.
    ExpectErrorMessage("test/lambda/negative/semantic/filter_context_root_only.ls",
        "error[E238]: filter body must mention `~`");
}

TEST_F(NegativeScriptTest, SemanticError_ForGroupKeyNeedsName) {
    // FC9/S14.1.2v2: a computed group key gets no generated or empty name
    ExpectErrorMessage("test/lambda/negative/semantic/for_group_key_name.ls",
        "error[E239]: group key needs a name: write `as NAME`");
}

TEST_F(NegativeScriptTest, SemanticError_ForGroupKeyNameCollision) {
    // FC9/S14.1.2v2: key names share the post-group scope with `into`
    ExpectErrorMessage("test/lambda/negative/semantic/for_group_key_collision.ls",
        "error[E209]: group key name 'region' is already used in this `group by`");
}

TEST_F(NegativeScriptTest, SemanticError_ForJoinNonEquiOn) {
    // FC5/S14.1.3: a non-equi `on` is a compile error, never an empty result
    ExpectErrorMessage("test/lambda/negative/semantic/for_join_non_equi.ls",
        "error[E239]: join `on` supports only equality tests");
}

TEST_F(NegativeScriptTest, SemanticError_ForClausePlacement) {
    // S14.1.2v2: row clauses precede `group by`, group clauses follow it, once each
    const char* script = "test/lambda/negative/semantic/for_clause_placement.ls";
    ExpectErrorMessage(script, "error[E239]: repeated `where`");
    ExpectErrorMessage(script, "error[E239]: `where` after `group by`");
    ExpectErrorMessage(script, "error[E239]: `let` after `group by`");
    ExpectErrorMessage(script, "error[E239]: `order by`, `limit` and `offset` go after `group by`");
    ExpectErrorMessage(script, "error[E239]: repeated `limit`");
}

TEST_F(NegativeScriptTest, SyntaxError_SignatureReturnLineStart) {
    ExpectErrorCode("test/lambda/negative/syntax/fn_signature_return_line_start.ls",
        "error[E100]");
    ExpectErrorMessage("test/lambda/negative/syntax/fn_signature_return_line_start.ls",
        "a function type's return type starts on the line of its ')'");
}

TEST_F(NegativeScriptTest, SyntaxError_ImportSlashSeparator) {
    ExpectErrorMessage("test/lambda/negative/syntax/import_slash_separator.ls",
        "import paths separate names with '.'");
}

TEST_F(NegativeScriptTest, SyntaxError_PathIntegerKeyRange) {
    ExpectErrorCode("test/lambda/negative/syntax/path_integer_key_range.ls", "error[E103]");
}

TEST_F(NegativeScriptTest, SyntaxError_RetiredDecimalSuffix) {
    ExpectErrorWithoutCrash("test/lambda/negative/syntax/retired_decimal_suffix.ls");
}

TEST_F(NegativeScriptTest, SyntaxError_UnexpectedToken) {
    ExpectErrorWithoutCrash("test/lambda/negative/syntax/unexpected_token.ls");
}

TEST_F(NegativeScriptTest, SyntaxError_StatementComparisonAmbiguousWithElement) {
    ExpectErrorMessage("test/lambda/negative/syntax/statement_comparison_ambiguous.ls",
        "'<' and '>' are ambiguous with element syntax at statement level");
}

TEST_F(NegativeScriptTest, SyntaxError_UnexpectedEOF) {
    ExpectErrorWithoutCrash("test/lambda/negative/syntax/unexpected_eof.ls");
}

// --- Semantic Error Tests (2xx) ---

TEST_F(NegativeScriptTest, SemanticError_UndefinedVariable) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/undefined_variable.ls");
}

TEST_F(NegativeScriptTest, SemanticError_UndefinedFunction) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/undefined_function.ls");
}

TEST_F(NegativeScriptTest, SemanticError_TypeMismatch) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/type_mismatch.ls");
}

TEST_F(NegativeScriptTest, ErrorOperatorsRetainReturnAndAcknowledgmentObligations) {
    const char* paths[] = {
        "test/lambda/negative/semantic/error_if_return.ls",
        "test/lambda/negative/semantic/error_not_return.ls",
        "test/lambda/negative/semantic/error_or_return.ls",
        "test/lambda/negative/semantic/error_eq_return.ls",
    };
    for (const char* path : paths) {
        ExpectRejectedOnEveryTier(path, false,
            "error[E208]: function 'rejected' may return error from call to 'int'");
    }
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/error_or_unhandled_channel.ls",
        false, "error[E228]: error from 'risky' must be handled");
}

TEST_F(NegativeScriptTest, SemanticError_ImplicitFnReturnMustContainError) {
    ScriptResult result = run_lambda_script(
        "test/lambda/negative/semantic/implicit_fn_error_return.ls");
    EXPECT_NE(result.exit_code, 0) << result.output;
    EXPECT_NE(strstr(result.output.c_str(),
        ":9:3: error[E208]: function 'leaks_error' may return error from call to 'may_fail': "
        "callee's return contract admits an error outcome"), nullptr) << result.output;
    EXPECT_NE(strstr(result.output.c_str(),
        "help: The implicit return contract `any \\ error` excludes error."), nullptr) << result.output;
    EXPECT_NE(strstr(result.output.c_str(),
        "declare `T^` / `T | error`"), nullptr) << result.output;
    EXPECT_EQ(strstr(result.output.c_str(), "Narrow the argument"), nullptr) << result.output;
}

TEST_F(NegativeScriptTest, ErrorAdmittingReturnStillChecksNormalAlternatives) {
    ScriptResult result = run_lambda_script(
        "test/lambda/negative/semantic/outcome_success_mismatch.ls", true);
    EXPECT_NE(result.exit_code, 0) << result.output;
    EXPECT_NE(strstr(result.output.c_str(),
        "return from 'wrong' expected int | error, got null"), nullptr) << result.output;
    EXPECT_EQ(strstr(result.output.c_str(), "excludes error"), nullptr) << result.output;
}

TEST_F(NegativeScriptTest, InferredReturnIncludesEarlyPropagatedErrors) {
    ExpectErrorMessage("test/lambda/negative/semantic/implicit_propagation_overwritten.ls",
        "error[E228]: error from 'escaping' must be handled");
}

TEST_F(NegativeScriptTest, AnyJoinsRetainKnownErrorOutcomes) {
    ExpectErrorMessage("test/lambda/negative/semantic/error_any_join_unhandled.ls",
        "function 'hidden' may return error from call to 'error'");
    ExpectErrorMessage("test/lambda/negative/semantic/error_any_join_unhandled.ls",
        "function 'forward_any' body returns type error");
    ExpectErrorMessage("test/lambda/negative/semantic/error_any_join_unhandled.ls",
        "function 'underlying' body returns type error");
}

TEST_F(NegativeScriptTest, ViewBodiesOwnTheirReturnContract) {
    ExpectErrorMessage("test/lambda/negative/semantic/error_view_default_return.ls",
        "function 'implicit' may return error");
    ExpectErrorMessage("test/lambda/negative/semantic/error_view_plain_return.ls",
        "function 'plain' may return error");
    ExpectErrorMessage("test/lambda/negative/semantic/error_view_return_mismatch.ls",
        "body returns type int, declared return type string");
    ExpectErrorMessage("test/lambda/negative/semantic/error_view_state_clean_propagation.ls",
        "propagation requires an enclosing return contract that admits error");
}

TEST_F(NegativeScriptTest, WholeArrayErrorsRequireAnAdmittingReceiver) {
    ExpectErrorMessage("test/lambda/negative/semantic/error_declared_array_outcome.ls",
        "cannot initialize 'values' of type int[] with int[] | error");
}

TEST_F(NegativeScriptTest, NestedOperandAdmissionRetainsItsOutcome) {
    ExpectErrorMessage("test/lambda/negative/semantic/error_nested_argument_outcome.ls",
        "cannot initialize 'narrowed' of type int with int | error");
}

TEST_F(NegativeScriptTest, FailedReceiverRetainsItsFieldOutcome) {
    ExpectErrorMessage("test/lambda/negative/semantic/error_declared_field_outcome.ls",
        "cannot initialize 'value' of type int with int | error");
}

TEST_F(NegativeScriptTest, PropagationDistinguishesWrittenAndInferredContracts) {
    ExpectErrorMessage("test/lambda/negative/semantic/error_explicit_clean_propagation.ls",
        "explicit contract excludes error");
    ScriptResult result = run_lambda_script("test/lambda/proc/error_defensive_propagation.ls", true);
    EXPECT_EQ(result.exit_code, 0) << result.output;
    EXPECT_NE(strstr(result.output.c_str(), "defensive postfix `^`"), nullptr) << result.output;
    EXPECT_NE(strstr(result.output.c_str(), "[7, 7, true]"), nullptr) << result.output;
}

TEST_F(NegativeScriptTest, UnknownCallAdmissionMustHaveAReceiver) {
    ExpectErrorMessage("test/lambda/negative/semantic/unknown_call_outcome_overwritten.ls",
        "error[E228]: error from 'f' must be handled");
    ExpectErrorMessage("test/lambda/negative/semantic/unknown_call_outcome_overwritten.ls",
        "error[E228]: error from 'failed' must be handled");
    ExpectErrorMessage("test/lambda/negative/semantic/error_scalar_pipe_return.ls",
        "function 'scalar_mapping' may return error from call to 'failed'");
}

TEST_F(NegativeScriptTest, SemanticError_ReturnErrorExplainsArgumentContract) {
    ScriptResult result = run_lambda_script(
        "test/lambda/negative/semantic/implicit_fn_error_argument.ls");
    EXPECT_NE(result.exit_code, 0) << result.output;
    // named arguments are reported in parameter order; a pipe's receiver is slot one.
    static const char* const expected[] = {
        ":3:41: error[E208]: function 'positional' may return error from call to 'render': argument 2 ('title')",
        ":4:39: error[E208]: function 'named' may return error from call to 'render': argument 2 ('title')",
        ":5:25: error[E208]: function 'piped' may return error from call to 'render': argument 1 ('prefix')",
        "has type any, which may contain error; parameter requires string",
        "function 'implicit' may return error from call to 'consume': argument 1 ('value') has type any, "
        "which may contain error; parameter requires any \\ error",
        "help: The declared return contract `string` excludes error.",
        "Narrow the argument to an error-free type or handle its error before this call."
    };
    for (const char* message : expected) {
        EXPECT_NE(strstr(result.output.c_str(), message), nullptr) << message << "\n" << result.output;
    }
}

TEST_F(NegativeScriptTest, SemanticError_ReturnErrorHelpSurvivesWarningMode) {
    const char* args[] = {LAMBDA_EXE, "--no-log", "--static-warning",
        "test/lambda/negative/semantic/implicit_fn_error_argument.ls", NULL};
    ShellOptions options = {0};
    options.merge_stderr = true;
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    EXPECT_EQ(result.exit_code, 0);
    ASSERT_NE(result.stdout_buf, nullptr);
    EXPECT_NE(strstr(result.stdout_buf, "warning[E208]"), nullptr) << result.stdout_buf;
    EXPECT_NE(strstr(result.stdout_buf,
        "help: The implicit return contract `any \\ error` excludes error."), nullptr) << result.stdout_buf;
    shell_result_free(&result);
}

TEST_F(NegativeScriptTest, SemanticError_ReturnErrorIdentifiesUncontainedOrigin) {
    ScriptResult result = run_lambda_script(
        "test/lambda/negative/semantic/implicit_fn_error_origin.ls");
    EXPECT_NE(result.exit_code, 0) << result.output;
    EXPECT_NE(strstr(result.output.c_str(),
        ":5:59: error[E208]: function 'branches' may return error from call to 'first': "
        "callee's return contract admits an error outcome"), nullptr) << result.output;
    EXPECT_EQ(strstr(result.output.c_str(), "may return error from call to 'handled'"), nullptr) << result.output;
    EXPECT_EQ(strstr(result.output.c_str(), "may return error from call to 'second'"), nullptr) << result.output;
    EXPECT_NE(strstr(result.output.c_str(),
        "function 'builtin' may return error from call to 'int': call result has type int | error"),
        nullptr) << result.output;
}

TEST_F(NegativeScriptTest, FilteredHandlerSelectorNamesAType) {
    ExpectErrorMessage("test/lambda/negative/semantic/filtered_handler_value_selector.ls",
        "an error handler selector must name a type or pattern");
}

TEST_F(NegativeScriptTest, FilteredHandlerRetainsUnmatchedErrorObligation) {
    ExpectErrorMessage("test/lambda/negative/semantic/filtered_handler_unhandled.ls", "error[E228]");
}

TEST_F(NegativeScriptTest, OrdinaryErrorResultCannotBeOverwritten) {
    ExpectErrorMessage("test/lambda/negative/semantic/outcome_overwritten.ls", "error[E228]");
}

TEST_F(NegativeScriptTest, ReturnedErrorNeedsAcknowledgment) {
    ExpectErrorMessage("test/lambda/negative/semantic/returned_error_unhandled.ls", "error[E228]");
}

TEST_F(NegativeScriptTest, RejectedStoreOutcomeCannotBeOverwritten) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/store_error_overwritten.ls", true,
        "error[E228]: error from 'write_local' must be handled");
}

TEST_F(NegativeScriptTest, ConversionPreservesItsErrorObligation) {
    ExpectErrorMessage("test/lambda/negative/semantic/conversion_error_unhandled.ls", "error[E228]");
}

TEST_F(NegativeScriptTest, DeferredCallAdmissionCannotBeSilentlyOverwritten) {
    ExpectErrorMessage("test/lambda/negative/semantic/call_admission_overwritten.ls", "error[E228]");
}

TEST_F(NegativeScriptTest, IdentityHandlerCannotSoftenAnyOutcome) {
    ExpectErrorMessage("test/lambda/negative/semantic/handler_recovery_any_unhandled.ls", "error[E228]");
}

TEST_F(NegativeScriptTest, EventHandlerCannotOverwriteAnUnacknowledgedOutcome) {
    ExpectErrorMessage("test/lambda/negative/semantic/event_error_overwritten.ls", "error[E228]");
}

TEST_F(NegativeScriptTest, AssignmentRetainsItsDeclaredAdmissionTarget) {
    ExpectErrorMessage("test/lambda/negative/semantic/assignment_error_admission.ls",
        "assignment to 'value' is incompatible with its declared type (expected int, got int | error)");
}

TEST_F(NegativeScriptTest, ComputedCalleeErrorNeedsAnAdmittingReturn) {
    ExpectErrorMessage("test/lambda/negative/semantic/error_computed_callee_return.ls",
        "error[E208]");
}

TEST_F(NegativeScriptTest, DefaultCannotPropagateThroughACleanReturn) {
    ExpectErrorMessage("test/lambda/negative/semantic/error_default_clean_return.ls",
        "error[E228]");
}

TEST_F(NegativeScriptTest, ReturnAdmissionFailuresNeedTheirOwnReceiver) {
    ExpectErrorMessage("test/lambda/negative/semantic/error_return_admission_binding.ls",
        "cannot initialize 'value' of type float[] with float[] | error");
    ExpectErrorMessage("test/lambda/negative/semantic/error_return_admission_overwritten.ls",
        "error[E228]");
    ExpectErrorMessage("test/lambda/negative/semantic/error_return_admission_forward.ls",
        "callee's deferred return validation may fail");
}

TEST_F(NegativeScriptTest, LoopCarriedValidationErrorCannotUseCleanReturn) {
    ExpectErrorMessage("test/lambda/negative/semantic/loop_error_clean_return.ls", "error[E208]");
}

TEST_F(NegativeScriptTest, TypedErrorCaretIsRetired) {
    ExpectErrorMessage("test/lambda/negative/semantic/typed_error_caret_retired.ls",
        "typed 'T^E' is removed");
}

TEST_F(NegativeScriptTest, DeferredLocalAdmissionWarnsAndKeepsRuntimeValidation) {
    ScriptResult result = run_lambda_script("test/lambda/admission_runtime_type.ls");
    EXPECT_EQ(result.exit_code, 0) << result.output;
    EXPECT_NE(strstr(result.output.c_str(), "warning[E241]"), nullptr) << result.output;
    EXPECT_NE(strstr(result.output.c_str(), "expected int, got string 'bad'"), nullptr) << result.output;
}

TEST_F(NegativeScriptTest, ExplicitAnyAdmissionIsProvenWithoutWarning) {
    ScriptResult result = run_lambda_script("test/lambda/error_outcome_unification.ls");
    EXPECT_EQ(result.exit_code, 0) << result.output;
    EXPECT_EQ(strstr(result.output.c_str(), "warning[E241]"), nullptr) << result.output;
}

TEST_F(NegativeScriptTest, SemanticError_EnforcingCallNeedsImmediateAcknowledgment) {
    ExpectErrorMessage("test/lambda/negative/semantic/unhandled_error_expression.ls",
        "handle with 'risky(...) ^ { ... }'");
}

// S7.5.1v6: recomputing operator outcomes must retain an unpropagated call error.
TEST_F(NegativeScriptTest, SemanticError_OperatorRefreshRetainsUnhandledErrors) {
    ExpectErrorMessage("test/lambda/negative/semantic/operator_refresh_unhandled.ls",
        "error[E228]: error from 'later' must be handled");
}

// S7.5.2v4/S7.5.5/S7.8.2: retained outcomes acknowledge independently;
// the later print cannot acknowledge an overwritten mkdir result.
TEST_F(NegativeScriptTest, SemanticError_AcknowledgmentUsesEachReceiver) {
    const char* script = "test/lambda/negative/semantic/unhandled_error_positions.ls";
    ScriptResult result = run_lambda_script(script, true);
    EXPECT_NE(result.exit_code, 0) << result.output;
    EXPECT_NE(strstr(result.output.c_str(), ":15:5: error[E228]"), nullptr) << result.output;
    static const char* const sites[] = {":5:13: error[E228]", ":7:33: error[E228]",
        ":10:13: error[E228]", ":17:9: error[E228]"};
    for (const char* site : sites) {
        EXPECT_EQ(strstr(result.output.c_str(), site), nullptr)
            << "unexpected " << site << "\n" << result.output;
    }
}

TEST_F(NegativeScriptTest, SemanticError_DynamicProcedureCallFromFunction) {
    ExpectErrorMessage("test/lambda/negative/semantic/dynamic_call_proc_in_fn.ls",
        "call: cannot call a procedure (pn) from a function (fn)");
}

TEST_F(NegativeScriptTest, SemanticError_CallableEffectBounds) {
    const char* resource_error = "this call acquires resources outside the current callable's effect bound";
    for (const char* script : {
            "test/lambda/negative/semantic/effect_bound_resource_helper.ls",
            "test/lambda/negative/semantic/effect_bound_opaque_resource_helper.ls"}) {
        ExpectRejectedOnEveryTier(script, false, resource_error);
    }
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/effect_default_pure.ls", false,
        "a default callback exceeds the caller's effect bound");
}

// S12.1.1v2 (LR03-24): every `that` predicate is `fn` context -- a declared
// type, a field and an object-level constraint, and an inline arm in a `pn`.
// The colour walk never entered a type expression, so the JIT ran the effect
// inside `is` while T0's allow-list answered `false`.
TEST_F(NegativeScriptTest, SemanticError_PredicateIsFnContext) {
    static const char* const sites[] = {"7:21", "8:24", "8:42", "11:19"};
    for (const char* site : sites) {
        char expected[160];
        snprintf(expected, sizeof(expected), "predicate_calls_pn.ls:%s: error[E224]: "
            "'eff' is a procedure (pn) and cannot be called from a function (fn)", site);
        ExpectErrorMessage("test/lambda/negative/semantic/predicate_calls_pn.ls", expected);
    }
}

TEST_F(NegativeScriptTest, SemanticError_ArityMismatch) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/arity_mismatch.ls");
}

TEST_F(NegativeScriptTest, SemanticError_DuplicateParam) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/duplicate_param.ls");
}

TEST_F(NegativeScriptTest, SemanticError_DuplicateVariable) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/duplicate_variable.ls");
}

TEST_F(NegativeScriptTest, SemanticError_DuplicateType) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/duplicate_type.ls");
}

TEST_F(NegativeScriptTest, SemanticError_DuplicateFunction) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/duplicate_function.ls");
}

TEST_F(NegativeScriptTest, SemanticError_DuplicateMixed) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/duplicate_mixed.ls");
}

TEST_F(NegativeScriptTest, SemanticError_ImmutableAssignment) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/immutable_assignment.ls");
}

TEST_F(NegativeScriptTest, SemanticError_ImmutableInteriorAssignment) {
    ExpectErrorMessage("test/lambda/negative/semantic/immutable_interior_assignment.ls",
        "cannot mutate through immutable binding");
}

// D7.6.3 / S9.1.3v4: native `var` procedures run the Lambda pn borrow checks.
TEST_F(NegativeScriptTest, SemanticError_NativeVarArguments) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/native_var_immutable.ls", true,
        "must be a mutable `var` binding");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/native_var_not_place.ls", true,
        "must be a local `var` binding or a member/index place of one");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/native_var_bound.ls", true,
        "must conform to map, got int");
}

TEST_F(NegativeScriptTest, SemanticError_ImmutablePipeBorrow) {
    const char* tiers[] = {"jit", "interp"};
    for (const char* tier : tiers) {
        ScriptResult result = run_lambda_script(
            "test/lambda/negative/semantic/immutable_pipe_borrow.ls", true, tier);
        EXPECT_NE(result.exit_code, 0);
        EXPECT_NE(strstr(result.output.c_str(), "error[E211]"), nullptr);
        EXPECT_NE(strstr(result.output.c_str(), "must be a mutable `var` binding"), nullptr);
    }
}

TEST_F(NegativeScriptTest, SemanticError_ProcMethodRequiresMutableReceiver) {
    ExpectErrorMessage("test/lambda/negative/semantic/proc_method_let_receiver.ls",
        "mutating method 'increment' needs a `var` binding receiver");
}

TEST_F(NegativeScriptTest, SemanticError_ProcMethodCannotBeTakenAsValue) {
    ExpectErrorMessage("test/lambda/negative/semantic/proc_method_reference.ls",
        "procedure method 'increment' cannot be used as a value; call it directly");
}

TEST_F(NegativeScriptTest, SemanticError_CaptureMutation) {
    ExpectErrorMessage("test/lambda/negative/semantic/capture_mutation.ls",
                       "changed invisibly by a previous call");
}

TEST_F(NegativeScriptTest, SemanticError_StartOutsideProcedure) {
    ExpectErrorMessage("test/lambda/negative/semantic/start_outside_pn.ls",
        "`start` is only allowed inside a procedure (pn)");
}

TEST_F(NegativeScriptTest, SemanticError_StartRequiresProcedureCall) {
    ExpectErrorMessage("test/lambda/negative/semantic/start_non_pn.ls",
        "`start` first argument must resolve to a procedure (pn)");
}

TEST_F(NegativeScriptTest, SemanticError_StartRejectsMutableCapture) {
    ExpectErrorMessage("test/lambda/negative/semantic/start_mutable_capture.ls",
        "`start` cannot capture mutable var 'value'");
}

TEST_F(NegativeScriptTest, SemanticError_StartRejectsUnsupportedMode) {
    ExpectErrorMessage("test/lambda/negative/semantic/start_unsupported_mode.ls",
        "`start` mode 'process' is not implemented yet; use 'task'");
}

// S13.3.1v2: the only owner a start site can name is the running document.
TEST_F(NegativeScriptTest, SemanticError_StartRejectsUnknownOwner) {
    ExpectErrorMessage("test/lambda/negative/semantic/start_owner_invalid.ls",
        "`start` option 'owner' must be the literal symbol 'document'");
}

TEST_F(NegativeScriptTest, SemanticError_VarTypeMismatch) {
    ExpectErrorWithoutCrash("test/lambda/negative/semantic/var_type_mismatch.ls");
}

TEST_F(NegativeScriptTest, SemanticError_SizedIntegerOverflow) {
    ExpectErrorCode("test/lambda/negative/semantic/sized_integer_overflow.ls", "error[E108]");
}

TEST_F(NegativeScriptTest, SemanticError_SizedConstantConversionOverflow) {
    ExpectErrorCode("test/lambda/negative/semantic/sized_constant_conversion_overflow.ls", "error[E108]");
}

// S4.1.5: a sized constant expression that leaves its lane is a compile error.
TEST_F(NegativeScriptTest, SemanticError_SizedConstantExpressionOverflow) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/sized_constant_overflow.ls", false,
        "sized integer constant expression overflows u8");
}

TEST_F(NegativeScriptTest, SemanticError_SizedConstantNegationOverflow) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/sized_constant_negation.ls", false,
        "sized integer constant expression overflows u8");
}

TEST_F(NegativeScriptTest, SemanticError_SizedLiteralBareMinimum) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/sized_literal_bare_min.ls", false,
        "sized integer literal '128' overflows i8");
}

TEST_F(NegativeScriptTest, SemanticError_SizedLiteralI64Range) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/sized_literal_i64_range.ls", false,
        "sized integer literal '18446744073709551615' overflows i64");
}

TEST_F(NegativeScriptTest, SemanticError_FunctionArgumentLimit) {
    ExpectErrorMessage("test/lambda/negative/semantic/function_argument_limit.ls",
        "function formal count 17 exceeds Core Lambda limit 16");
}

TEST_F(NegativeScriptTest, SemanticError_IntegralLiteralZero) {
    ExpectErrorMessage("test/lambda/negative/semantic/integral_literal_zero.ls",
        "integral division or remainder by literal zero");
}

TEST_F(NegativeScriptTest, SemanticError_ReservedLastKeyword) {
    ExpectErrorMessage("test/lambda/negative/semantic/reserved_last_keyword.ls",
        "reserved keyword");
}

TEST_F(NegativeScriptTest, SemanticError_OperatorComparabilitySymbol) {
    ExpectErrorMessage("test/lambda/negative/semantic/operator_comparability_symbol.ls",
        "no magnitude");
}

// --- Runtime Error Tests (3xx) ---

TEST_F(NegativeScriptTest, RuntimeError_NullReference) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/null_reference.ls");
}

TEST_F(NegativeScriptTest, RuntimeError_DivisionByZero) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/division_by_zero.ls");
}

TEST_F(NegativeScriptTest, RuntimeError_IndexOutOfBounds) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/index_out_of_bounds.ls");
}

TEST_F(NegativeScriptTest, RuntimeError_InvalidOperation) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/invalid_operation.ls");
}

TEST_F(NegativeScriptTest, RuntimeError_OperatorComparabilityDynamic) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/operator_comparability_dynamic.ls");
}

// Stack overflow test - uses Phase 2 signal-based handler (sigaltstack/SEH)
// for graceful recovery instead of crashing with SIGSEGV
TEST_F(NegativeScriptTest, RuntimeError_StackOverflow) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/stack_overflow.ls");
}

// S7.11.1v2: JIT calls bypass T0's depth counter, so this must exercise the
// native entry guard rather than relying on AUTO's interpreter fallback.
TEST_F(NegativeScriptTest, RuntimeError_StackOverflowJit) {
    const char* script = "test/lambda/negative/runtime/stack_overflow.ls";
    ScriptResult result = run_lambda_script(script, false, "jit");
    EXPECT_NE(result.exit_code, 0) << "Expected JIT script to fail: " << script;
    EXPECT_NE(strstr(result.output.c_str(), "error[E308]: Stack overflow"), nullptr)
        << "Expected recoverable JIT stack overflow:\n" << result.output;
    EXPECT_EQ(result.output.find("Segmentation fault"), std::string::npos)
        << "JIT script crashed:\n" << result.output;
}

TEST_F(NegativeScriptTest, RuntimeError_CallNonFunction) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/test_call_nonfunc.ls");
}

TEST_F(NegativeScriptTest, RuntimeError_ClosureCallStack) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/test_closure_call_stack.ls");
}

TEST_F(NegativeScriptTest, RuntimeError_DeepCallStack) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/test_deep_call_stack.ls");
}

TEST_F(NegativeScriptTest, RuntimeError_DivByZero) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/test_div_zero.ls");
}

TEST_F(NegativeScriptTest, RuntimeError_TooManyArgs) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/test_too_many_args.ls");
}

TEST_F(NegativeScriptTest, RuntimeError_TypeError) {
    ExpectErrorWithoutCrash("test/lambda/negative/runtime/test_type_error.ls");
}

// --- Fuzzy Crash Regression Tests ---

TEST_F(NegativeScriptTest, FuzzyCrash_EmptyParenthesizedExpr) {
    ExpectErrorWithoutCrash("test/lambda/negative/fuzzy_crashes/empty_parenthesized_expr.ls");
}

TEST_F(NegativeScriptTest, FuzzyCrash_ClosureJitCorruption) {
    ExpectErrorWithoutCrash("test/lambda/negative/fuzzy_crashes/closure_jit_corruption.ls");
}

TEST_F(NegativeScriptTest, FuzzyCrash_TypeValidationGenericMapArray) {
    ExpectErrorWithoutCrash("test/lambda/negative/fuzzy_crashes/type_validation_generic_map_array.ls");
}

TEST_F(NegativeScriptTest, FuzzyCrash_ErrorNumericMember) {
    ExpectErrorCode("test/lambda/negative/fuzzy_crashes/error_numeric_member.ls",
                    "Script execution failed");
}

// --- I/O Error Tests (4xx) ---

TEST_F(NegativeScriptTest, IOError_FileNotFound) {
    ExpectErrorWithoutCrash("test/lambda/negative/io/file_not_found.ls");
}

TEST_F(NegativeScriptTest, IOError_ParseError) {
    ExpectErrorWithoutCrash("test/lambda/negative/io/parse_error.ls");
}

//==============================================================================
// Keyword-as-name rulings (S16.10) and sys-func shadowing (S12.3.7)
//==============================================================================

// S16.10.1v2: construct-leading words are rejected as binding names at the
// DECLARATION site. Before this, `let type = 1` parsed and `type` then read
// the base type — a silent wrong answer.
TEST_F(NegativeScriptTest, KeywordBarredAsBindingName) {
    ExpectErrorMessage("test/lambda/negative/semantic/keyword_binding_barred.ls",
                       "is a reserved keyword and cannot be used as a name");
}

// An import alias is a binding, so it takes the same bar; the old behaviour
// accepted the import and failed at every use.
TEST_F(NegativeScriptTest, KeywordImportAliasRejected) {
    ExpectErrorMessage("test/lambda/negative/semantic/keyword_import_alias.ls",
                       "an import alias must be a plain identifier");
}

// There is no quoted escape: `import 'edit':` previously created a binding
// that no use site could reach (symbols never implicitly read bindings).
TEST_F(NegativeScriptTest, KeywordImportAliasQuotedRejected) {
    ExpectErrorMessage("test/lambda/negative/semantic/keyword_import_alias_quoted.ls",
                       "an import alias must be a plain identifier");
}

// S12.3.7: a non-callable shadow raises the ordinary not-callable error and
// must never fall back to the shadowed builtin (this returned 3 before).
TEST_F(NegativeScriptTest, SysFuncShadowNonCallableDoesNotFallBack) {
    // The runtime's "call target is not a function" goes to the log, which
    // this harness does not capture, so assert the claim itself: the call
    // fails, and it does NOT quietly yield the builtin `sum([1,2])` == 3.
    ScriptResult result = run_lambda_script(
        "test/lambda/negative/semantic/sysfunc_shadow_not_callable.ls");
    EXPECT_NE(result.exit_code, 0) << "expected the non-callable shadow to fail";
    EXPECT_EQ(result.output.find("3"), std::string::npos)
        << "a non-callable shadow must not fall back to the builtin\nOutput: "
        << result.output;
}

TEST_F(NegativeScriptTest, TypeBinderDiagnosticsRemainSpecific) {
    // S11.4.8: these are semantic binder diagnostics, not generic parse errors.
    ExpectErrorMessage("test/lambda/negative/semantic/type_binder_collision.ls",
        "binder 'int' conflicts with a base type");
    ExpectErrorMessage("test/lambda/negative/semantic/type_binder_bound_mismatch.ls",
        "binder sites for 'T' must share one bound");
    ExpectErrorMessage("test/lambda/negative/semantic/type_binder_forward_ref.ls",
        "binder 'T' must be introduced before it is referenced");
    ExpectErrorMessage("test/lambda/negative/semantic/type_binder_return.ls",
        "a binder is not allowed in a return type");
    ExpectErrorMessage("test/lambda/negative/semantic/type_binder_trailing_that.ls",
        "a binder must follow the complete parameter contract");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/type_binder_value_mismatch.ls",
        false, "argument 1 must be an explicit type value");
}

TEST_F(NegativeScriptTest, TypeSubtypeDiagnosticsRemainSpecific) {
    // S11.1.4: `<:` is a type relation, with function variance deferred by TGO14(b).
    ExpectErrorMessage("test/lambda/negative/semantic/type_subtype_non_type.ls",
        "operator `<:` requires type values");
    ExpectErrorMessage("test/lambda/negative/semantic/type_subtype_function.ls",
        "operator `<:` does not support function types until variance is specified");
}

//==============================================================================
// Main
//==============================================================================

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

// S16.9.5 applies to nominal constructors as well as structural patterns.
TEST_F(NegativeScriptTest, NominalOptionalFieldsKeepPresenceSeparateFromNullability) {
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/object_nullable_required.ls",
        false, "missing required field 'value'");
    ExpectRejectedOnEveryTier("test/lambda/negative/semantic/object_optional_null.ls",
        false, "expects int, but got null");
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/object_optional_dynamic_null.ls",
        false, "expected int, got null");
    ExpectRejectedOnEveryTier("test/lambda/negative/runtime/object_optional_spread_missing.ls",
        false, "missing required field 'name'");
}

#ifndef _WIN32
TEST(LambdaPhaseProfile, RetainsEveryScriptAndCompleteLongPaths) {
    StrBuf* directory = strbuf_new();
    ASSERT_NE(directory, nullptr);
    strbuf_append_str(directory, "./temp/phase_profile_capacity");
    ASSERT_TRUE(create_dir(directory->str));
    for (int i = 0; i < 9; i++) {
        strbuf_append_str(directory, "/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789");
        ASSERT_TRUE(create_dir(directory->str));
    }
    StrBuf* root = strbuf_new();
    StrBuf* script = strbuf_new();
    StrBuf* path = strbuf_new();
    StrBuf* module = strbuf_new();
    ASSERT_NE(root, nullptr); ASSERT_NE(script, nullptr);
    ASSERT_NE(path, nullptr); ASSERT_NE(module, nullptr);
    strbuf_append_format(root, "%s/_root.ls", directory->str);
    ASSERT_GT(root->length, 512u);
    for (int i = 0; i < 70; i++) {
        strbuf_reset(path); strbuf_reset(module);
        strbuf_append_format(path, "%s/_module%d.ls", directory->str, i);
        strbuf_append_format(module, "pub fn profile_module%d() => %d\n", i, i);
        write_text_file(path->str, module->str);
        strbuf_append_format(script, "import ._module%d\n", i);
    }
    strbuf_append_str(script, "42\n");
    write_text_file(root->str, script->str);
    const ShellEnvEntry environment[] = {
        {"LAMBDA_PROFILE", "1"}, {"LAMBDA_TEMP_DIR", "./temp/phase_profile_capacity"},
        {nullptr, nullptr}};
    ShellOptions options = {};
    options.env = environment;
    options.timeout_ms = 60000;
    const char* arguments[] = {LAMBDA_EXE, "--no-log", "--tier=interp", root->str, nullptr};
    ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, arguments, &options);
    EXPECT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
    EXPECT_STREQ(result.stdout_buf, "42\n");
    shell_result_free(&result);
    char* report = nullptr;
    ASSERT_TRUE(file_read_all("./temp/phase_profile_capacity/phase_profile.txt",
        MEM_CAT_EVAL, &report, nullptr));
    int records = 0;
    for (const char* line = report; line && *line;) {
        if (*line != '#') {
            const char* tab = strchr(line, '\t');
            ASSERT_NE(tab, nullptr);
            EXPECT_GT(tab - line, 512);
            records++;
        }
        const char* next = strchr(line, '\n');
        line = next ? next + 1 : nullptr;
    }
    EXPECT_EQ(records, 71);
    mem_free(report);
    strbuf_free(module); strbuf_free(path); strbuf_free(script);
    strbuf_free(root); strbuf_free(directory);
}
#endif

TEST(LambdaAttributePresence, FullAndFastValidationRequireNullableAttributes) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    Input* input = InputManager::create_input(nullptr);
    ASSERT_NE(input, nullptr);
    MarkBuilder builder(input);
    Item absent = builder.element("e").final();
    Item present = builder.element("e").attr("a", ItemNull).final();
    StrView name = {"a", 1};
    ShapeEntry field = {};
    field.name = &name;
    shape_entry_set_type(&field, lambda_type_nullable_normalized(pool, &TYPE_INT));
    TypeElmt type = {};
    type.type_id = LMD_TYPE_ELEMENT;
    type.name = {"e", 1}; type.shape = &field; type.length = 1;
    SchemaValidator* validator = schema_validator_create(pool);
    ASSERT_NE(validator, nullptr);
    for (bool fast : {false, true}) {
        validator->set_fast_mode(fast);
        field.is_optional = false;
        EXPECT_FALSE(validator->validate_type(absent.to_const(), (Type*)&type)->valid);
        EXPECT_TRUE(validator->validate_type(present.to_const(), (Type*)&type)->valid);
        field.is_optional = true;
        EXPECT_TRUE(validator->validate_type(absent.to_const(), (Type*)&type)->valid);
        EXPECT_TRUE(validator->validate_type(present.to_const(), (Type*)&type)->valid);
    }
    schema_validator_destroy(validator);
    pool_destroy(pool);
}
