/**
 * GC Heap Test Suite (GTest)
 * ==========================
 *
 * Tests for the dual-zone non-moving mark-and-sweep garbage collector:
 *
 * 1. Object allocation and tracking
 * 2. Data zone allocation
 * 3. Root registration
 * 4. Mark phase (mark items, trace objects)
 * 5. Sweep phase (free dead objects)
 * 6. Data compaction (nursery → tenured)
 * 7. Full collection cycle
 * 8. Collection triggers (threshold-based auto-GC)
 * 9. Exact side-stack root regions
 */

#include <gtest/gtest.h>
#include <cstring>
#include <cstdint>
#include <math.h>
#include <stdlib.h>

#include "../../lambda/lambda-data.hpp"
#include "lambda/input/input.hpp"
#include "lambda/core/lambda-decimal.hpp"
#include "../../lambda/runtime/heap_api.h"
#include "../../lambda/runtime/lambda-root-frame.hpp"
#include "../../lambda/runtime/transpiler.hpp"
#include "../../lambda/runtime/interp.hpp"
#include "../../lambda/runtime/root_vector.h"
#include "../../lambda/runtime/runtime-state.h"
#include "../../lambda/runtime/template_state.h"

extern "C" {
#include "lambda/lambda.h"
#include "../../lambda/runtime/gc/gc_heap.h"
#include "../../lambda/runtime/gc/gc_object_zone.h"
#include "../../lambda/runtime/gc/gc_data_zone.h"
#include "lib/mempool.h"
#include "lib/memtrack.h"
#include "../../lambda/runtime/side_stack.h"
#include "../../lambda/runtime/recovery_frame.h"
#include "../../lambda/runtime/lambda-stack.h"
}

extern "C" void heap_finalize_gc_objects(struct gc_heap* gc);

class ScriptImportOverlayTest : public ::testing::Test {
protected:
    Script root = {}, middle = {}, leaf = {}, template_owner = {}, retired = {};
    AstScript root_ast = {}, middle_ast = {};
    AstImportNode root_import = {}, leaf_import = {};

    void SetUp() override {
        root.cache_template = middle.cache_template = &template_owner;
        root.ast_root = &root_ast;
        middle.ast_root = &middle_ast;
        root_ast.child = &root_import;
        middle_ast.child = &leaf_import;
        root_import.node_type = leaf_import.node_type = AST_NODE_IMPORT;
        root_import.script = leaf_import.script = &retired;
        root.direct_imports = arraylist_new(1);
        middle.direct_imports = arraylist_new(1);
        ASSERT_NE(root.direct_imports, nullptr);
        ASSERT_NE(middle.direct_imports, nullptr);
        ASSERT_TRUE(arraylist_append(root.direct_imports, &middle));
        ASSERT_TRUE(arraylist_append(middle.direct_imports, &leaf));
    }

    void TearDown() override {
        if (root.direct_imports) arraylist_free(root.direct_imports);
        if (middle.direct_imports) arraylist_free(middle.direct_imports);
        if (leaf.direct_imports) arraylist_free(leaf.direct_imports);
    }
};

TEST_F(ScriptImportOverlayTest, ImportedBodyUsesTheReceivingDependencyInsteadOfItsRetiredSource) {
    EXPECT_EQ(lambda_ast_overlay_import_script(&root, &root_import), &middle);
    EXPECT_EQ(lambda_ast_overlay_import_script(&root, &leaf_import), &leaf);
    // an uncached caller can still analyze a body borrowed from a retained dependency.
    root.cache_template = nullptr;
    EXPECT_EQ(lambda_ast_overlay_import_script(&root, &leaf_import), &leaf);
}

TEST_F(ScriptImportOverlayTest, MissingRetainedImportFailsClosedAndClosureCyclesTerminate) {
    leaf.direct_imports = arraylist_new(1);
    ASSERT_NE(leaf.direct_imports, nullptr);
    ASSERT_TRUE(arraylist_append(leaf.direct_imports, &root));
    ASSERT_TRUE(arraylist_append(root.direct_imports, &leaf));
    AstImportNode absent = {};
    absent.script = &retired;
    EXPECT_EQ(lambda_ast_overlay_import_script(&root, &absent), nullptr);
    EXPECT_EQ(lambda_ast_overlay_import_script(&root, &leaf_import), &leaf);
}

TEST_F(ScriptImportOverlayTest, CrossLanguageAndUncachedConstructionKeepTheirOwnImportOwner) {
    leaf_import.is_cross_lang = true;
    EXPECT_EQ(lambda_ast_overlay_import_script(&root, &leaf_import), &retired);
    leaf_import.is_cross_lang = false;
    EXPECT_EQ(lambda_ast_overlay_import_script(nullptr, &leaf_import), &retired);
    EXPECT_EQ(lambda_ast_overlay_import_script(&leaf, &leaf_import), &retired);
    EXPECT_EQ(lambda_ast_overlay_import_script(&root, nullptr), nullptr);
}

// Use LMD_TYPE_* enum values from lambda.h directly — no local aliases needed.

// ============================================================================
// Test Fixture
// ============================================================================

class GCHeapTest : public ::testing::Test {
protected:
    gc_heap_t* gc = nullptr;

    void SetUp() override {
        gc = gc_heap_create();
        ASSERT_NE(gc, nullptr);
    }

    void TearDown() override {
        if (gc) {
            gc_heap_destroy(gc);
            gc = nullptr;
        }
    }

    // Helper: create a fake List-like object with items array. Keep this raw
    // fixture on the collector's checked ABI rather than its own offsets.
    void* make_list(int64_t length, int64_t capacity) {
        void* obj = gc_heap_calloc(gc, sizeof(LambdaGcListLayout), LMD_TYPE_ARRAY);
        EXPECT_NE(obj, nullptr);
        uint8_t* p = (uint8_t*)obj;
        p[LAMBDA_GC_OFF_CONTAINER_TYPE_ID] = LMD_TYPE_ARRAY;

        // allocate items from data zone
        size_t items_size = capacity * sizeof(uint64_t);
        void* items = gc_data_alloc(gc, items_size);
        EXPECT_NE(items, nullptr);
        memset(items, 0, items_size);

        *(void**)(p + LAMBDA_GC_OFF_LIST_ITEMS) = items;
        *(int64_t*)(p + LAMBDA_GC_OFF_LIST_LENGTH) = length;
        *(int64_t*)(p + LAMBDA_GC_OFF_LIST_CAPACITY) = capacity;
        return obj;
    }

    uint64_t* list_items(void* list) {
        return (uint64_t*)((LambdaGcListLayout*)list)->items;
    }

    // Helper: create a fake String object
    void* make_string(const char* text) {
        size_t len = strlen(text);
        // String: { len(4), chars[len+1] }
        size_t total = sizeof(int32_t) + len + 1;
        void* obj = gc_heap_alloc(gc, total, LMD_TYPE_STRING);
        EXPECT_NE(obj, nullptr);
        uint8_t* p = (uint8_t*)obj;
        *(int32_t*)p = (int32_t)len;
        memcpy(p + sizeof(int32_t), text, len + 1);
        return obj;
    }

    // Helper: tag a pointer as a List Item (container types use raw pointer as Item)
    // On 64-bit platforms, heap pointer high byte is 0, so this is just the pointer.
    uint64_t list_item(void* ptr) {
        return (uint64_t)(uintptr_t)ptr;
    }

    // Helper: tag a pointer as a String Item (tagged pointer with type byte in MSB)
    uint64_t string_item(void* ptr) {
        return ((uint64_t)LMD_TYPE_STRING << 56) | ((uint64_t)(uintptr_t)ptr & 0x00FFFFFFFFFFFFFF);
    }

    // Helper: tag a raw int as an INT Item (inline value in lower 56 bits)
    uint64_t int_item(int val) {
        return ((uint64_t)LMD_TYPE_INT << 56) | (uint64_t)(uint32_t)val;
    }
};

class UICollectionStorageTest : public GCHeapTest {
protected:
    EvalContext runtime{};
    Heap heap{};
    Arena* document_arena = nullptr;
    Pool* runtime_pool = nullptr;
    bool bound = false;

    void SetUp() override {
        GCHeapTest::SetUp();
        heap.gc = gc;
        heap.generation = 1;
        runtime.heap = &heap;
        runtime_pool = pool_create();
        ASSERT_NE(runtime_pool, nullptr);
        runtime.pool = runtime_pool;
        document_arena = arena_create_default();
        ASSERT_NE(document_arena, nullptr);
        runtime.ui_mode = true;
        runtime.arena = document_arena;
        bound = eval_context_init(&runtime);
        ASSERT_TRUE(bound);
    }

    void TearDown() override {
        if (bound) eval_context_shutdown(&runtime);
        arena_destroy(document_arena);
        pool_destroy(runtime_pool);
        GCHeapTest::TearDown();
    }
};

TEST_F(UICollectionStorageTest, RuntimeArrayBufferDoesNotUseDocumentArena) {
    Array* array = (Array*)gc_heap_calloc(gc, sizeof(Array), LMD_TYPE_ARRAY);
    ASSERT_NE(array, nullptr);
    array->type_id = LMD_TYPE_ARRAY;
    size_t before = arena_total_used(document_arena);
    expand_list((List*)array, nullptr);
    ASSERT_NE(array->items, nullptr);
    EXPECT_FALSE(arena_owns(document_arena, array->items));
    EXPECT_EQ(arena_total_used(document_arena), before);
    array->items[0] = {.item = i2it(42)};
    array->length = 1;
    uint64_t root = (uint64_t)array;
    gc_collect_with_root_region(gc, &root, 1, nullptr, 0);
    EXPECT_EQ(it2i(array->items[0]), 42);
}

TEST_F(UICollectionStorageTest, ArenaElementBufferKeepsDocumentOwnership) {
    Element* element = (Element*)arena_calloc(document_arena, sizeof(Element));
    ASSERT_NE(element, nullptr);
    element->type_id = LMD_TYPE_ELEMENT;
    expand_list((List*)element, nullptr);
    ASSERT_NE(element->items, nullptr);
    EXPECT_TRUE(arena_owns(document_arena, element->items));
}

TEST_F(UICollectionStorageTest, AttributeRootsFollowValueRepresentationAndArenaOwnership) {
    EXPECT_EQ(runtime_ui_attribute_root_count(nullptr), 0);
    EXPECT_EQ(runtime_ui_attribute_root_count(&runtime), 0);
    double samples[] = {0.0, -0.0, 1.5, -2.25, INFINITY, NAN};
    for (double sample : samples) {
        Item value = lambda_float_ptr_to_item(&sample);
        ASSERT_TRUE(lambda_item_is_self_contained(value.item));
        uint64_t original = value.item;
        ASSERT_TRUE(ui_prepare_element_field(&value));
        EXPECT_EQ(value.item, original);
    }
    EXPECT_EQ(runtime_ui_attribute_root_count(&runtime), 0);

    String* text = string_from_strview_arena(strview_init("text", 4), document_arena);
    ASSERT_NE(text, nullptr);
    Item text_item = {.item = s2it(text)};
    ASSERT_TRUE(ui_prepare_element_field(&text_item));
    ASSERT_NE(text_item.get_safe_string(), nullptr);
    EXPECT_STREQ(text_item.get_safe_string()->chars, "text");
    EXPECT_EQ(runtime_ui_attribute_root_count(&runtime), 0);

    Element* local = elmt_with_type(&EmptyElmt);
    Array* local_array = (Array*)arena_calloc(document_arena, sizeof(Array));
    Map* local_map = (Map*)arena_calloc(document_arena, sizeof(Map));
    ASSERT_TRUE(local && local_array && local_map);
    local_array->type_id = LMD_TYPE_ARRAY;
    local_map->type_id = LMD_TYPE_MAP;
    Item local_values[] = {{.element = local}, {.array = local_array}, {.map = local_map}};
    for (Item& value : local_values) {
        EXPECT_TRUE(arena_owns(document_arena, value.container));
        EXPECT_FALSE(gc_is_managed(gc, value.container));
        ASSERT_TRUE(ui_prepare_element_field(&value));
    }
    EXPECT_EQ(runtime_ui_attribute_root_count(&runtime), 0);

    Input* other_input = Input::create(runtime_pool);
    ASSERT_TRUE(other_input && other_input->arena);
    Element* foreign = (Element*)arena_calloc(other_input->arena, sizeof(Element));
    ASSERT_NE(foreign, nullptr);
    foreign->type_id = LMD_TYPE_ELEMENT;
    foreign->type = &EmptyElmt;
    Item foreign_item = {.element = foreign};
    EXPECT_FALSE(arena_owns(document_arena, foreign));
    ASSERT_TRUE(ui_prepare_element_field(&foreign_item));
    EXPECT_EQ(runtime_ui_attribute_root_count(&runtime), 1);

    // pointer-backed scalar representations keep their existing root entries.
    uint64_t tiny_bits = 1;
    double tiny = 0.0;
    memcpy(&tiny, &tiny_bits, sizeof(tiny));
    Item boxed = lambda_float_ptr_to_item(&tiny);
    ASSERT_FALSE(lambda_item_is_self_contained(boxed.item));
    ASSERT_TRUE(ui_prepare_element_field(&boxed));
    int64_t wide = INT64_MAX;
    Item wide_item = {.item = l2it(&wide)};
    ASSERT_FALSE(lambda_item_is_self_contained(wide_item.item));
    ASSERT_TRUE(ui_prepare_element_field(&wide_item));
    EXPECT_EQ(runtime_ui_attribute_root_count(&runtime), 3);

    Map* payload = (Map*)gc_heap_calloc(gc, sizeof(Map), LMD_TYPE_MAP);
    ASSERT_NE(payload, nullptr);
    payload->type_id = LMD_TYPE_MAP;
    payload->type = &EmptyMap;
    Item held = {.map = payload};
    ASSERT_TRUE(ui_prepare_element_field(&held));
    EXPECT_EQ(runtime_ui_attribute_root_count(&runtime), 4);
    gc_collect(gc, nullptr, 0);
    EXPECT_EQ(held.map->type, &EmptyMap);
    EXPECT_EQ(runtime_ui_attribute_root_count(&runtime), 4);
}

TEST_F(UICollectionStorageTest, AttributeRetypesAndExtensionsKeepDocumentOwnership) {
    Element* element = elmt_with_type(&EmptyElmt);
    ASSERT_NE(element, nullptr);
    Item owner = {.element = element};
    Item key = {.item = s2it(string_from_strview_arena(strview_init("first", 5), document_arena))};
    Item added = {.item = s2it(string_from_strview_arena(strview_init("next", 4), document_arena))};
    const Item values[] = {{.item = i2it(1)}, {.item = b2it(1)}, {.item = i2it(2)}, {.item = b2it(0)}};
    for (size_t i = 0; i < 4; i++) {
        ASSERT_EQ(get_type_id(map_literal_put(owner, key, values[i])), LMD_TYPE_ELEMENT);
        EXPECT_TRUE(arena_owns(document_arena, element->data));
        EXPECT_FALSE(element->is_data_migrated);
        // growth between retypes used to replace a flagged pool buffer with arena bytes.
        if (i == 1) {
            ASSERT_EQ(get_type_id(map_literal_put(owner, added, {.item = i2it(3)})), LMD_TYPE_ELEMENT);
            EXPECT_TRUE(arena_owns(document_arena, element->data));
            EXPECT_FALSE(element->is_data_migrated);
        }
    }
    EXPECT_EQ(fn_index(owner, key).item, b2it(0));
    EXPECT_EQ(it2i(fn_index(owner, added)), 3);
}

TEST_F(UICollectionStorageTest, DynamicElementShapesShareWithinTheirDocument) {
    Input* input = Input::create(runtime_pool);
    ASSERT_NE(input, nullptr);
    ASSERT_NE(input->arena, nullptr);
    Runtime document_runtime = {};
    document_runtime.ui_mode = true;
    document_runtime.result_input = input;
    struct InputBinding {
        EvalContext* context;
        Arena* previous_arena;
        Runtime* previous_runtime;
        ~InputBinding() { context->arena = previous_arena; context->runtime = previous_runtime; }
    } binding{&runtime, runtime.arena, runtime.runtime};
    runtime.arena = input->arena;
    runtime.runtime = &document_runtime;

    // computed-key literals carry this marker even before they have a slot.
    TypeElmt computed = EmptyElmt;
    computed.has_spread = true;
    Element* first = elmt_with_type(&computed);
    Element* second = elmt_with_type(&computed);
    ASSERT_TRUE(first && second);
    Item key = {.item = s2it(string_from_strview_arena(strview_init("label", 5), input->arena))};
    Item extra = {.item = s2it(string_from_strview_arena(strview_init("number", 6), input->arena))};
    Item one = {.item = s2it(string_from_strview_arena(strview_init("one", 3), input->arena))};
    Item two = {.item = s2it(string_from_strview_arena(strview_init("two", 3), input->arena))};
    Item first_item = {.element = first}, second_item = {.element = second};
    ASSERT_EQ(get_type_id(map_literal_put(first_item, key, one)), LMD_TYPE_ELEMENT);
    ASSERT_EQ(get_type_id(map_literal_put(second_item, key, two)), LMD_TYPE_ELEMENT);
    ASSERT_EQ(get_type_id(map_literal_put(first_item, extra, {.item = i2it(1)})), LMD_TYPE_ELEMENT);
    ASSERT_EQ(get_type_id(map_literal_put(second_item, extra, {.item = i2it(2)})), LMD_TYPE_ELEMENT);
    EXPECT_EQ(first->type, second->type);
    EXPECT_TRUE(((TypeElmt*)first->type)->has_spread);
    EXPECT_TRUE(arena_owns(input->arena, first->type));
    EXPECT_TRUE(arena_owns(input->arena, first->data));
    EXPECT_TRUE(arena_owns(input->arena, second->data));
    String* first_label = fn_index(first_item, key).get_safe_string();
    String* second_label = fn_index(second_item, key).get_safe_string();
    ASSERT_TRUE(first_label && second_label);
    EXPECT_STREQ(first_label->chars, "one");
    EXPECT_STREQ(second_label->chars, "two");
    Element* plain = elmt_with_type(&EmptyElmt);
    ASSERT_NE(plain, nullptr);
    Item plain_item = {.element = plain};
    ASSERT_EQ(get_type_id(map_literal_put(plain_item, key, one)), LMD_TYPE_ELEMENT);
    ASSERT_EQ(get_type_id(map_literal_put(plain_item, extra, {.item = i2it(1)})), LMD_TYPE_ELEMENT);
    EXPECT_NE(first->type, plain->type);
    EXPECT_FALSE(((TypeElmt*)plain->type)->has_spread);

    // retyping one shared field must not change the other element's contract.
    ASSERT_EQ(get_type_id(map_literal_put(first_item, key, {.item = i2it(42)})), LMD_TYPE_ELEMENT);
    EXPECT_EQ(it2i(fn_index(first_item, key)), 42);
    second_label = fn_index(second_item, key).get_safe_string();
    ASSERT_NE(second_label, nullptr);
    EXPECT_STREQ(second_label->chars, "two");
    EXPECT_TRUE(arena_owns(input->arena, first->type));
    EXPECT_TRUE(((TypeElmt*)first->type)->has_spread);
    EXPECT_TRUE(arena_owns(input->arena, first->data));

    // the untraced UI arena must retain a heap-valued attribute across GC.
    Map* payload = (Map*)gc_heap_calloc(gc, sizeof(Map), LMD_TYPE_MAP);
    ASSERT_NE(payload, nullptr);
    payload->type_id = LMD_TYPE_MAP;
    payload->type = &EmptyMap;
    Item payload_key = {.item = s2it(string_from_strview_arena(strview_init("payload", 7), input->arena))};
    ASSERT_EQ(get_type_id(map_literal_put(first_item, payload_key, {.map = payload})), LMD_TYPE_ELEMENT);
    gc_collect(gc, nullptr, 0);
    Item retained = fn_index(first_item, payload_key);
    ASSERT_EQ(get_type_id(retained), LMD_TYPE_MAP);
    EXPECT_EQ(retained.map, payload);
    EXPECT_EQ(retained.map->type, &EmptyMap);

    // a literal with a real unnamed spread slot cannot use the named-field tree.
    ShapeEntry spread = {};
    spread.type = &TYPE_MAP;
    TypeElmt unresolved = EmptyElmt;
    unresolved.has_spread = true;
    unresolved.shape = unresolved.last = &spread;
    unresolved.length = 1;
    ShapeEntry* added = nullptr;
    EXPECT_EQ(type_tree_add_map_field_chars(input, (TypeMap*)&unresolved,
        "other", 5, LMD_TYPE_INT, &added), nullptr);
    EXPECT_EQ(added, nullptr);

    Input* other_input = Input::create(runtime_pool);
    ASSERT_TRUE(other_input && other_input->arena);
    document_runtime.result_input = other_input;
    runtime.arena = other_input->arena;
    Element* other = elmt_with_type(&computed);
    ASSERT_NE(other, nullptr);
    ASSERT_EQ(get_type_id(map_literal_put({.element = other}, key, one)), LMD_TYPE_ELEMENT);
    EXPECT_TRUE(arena_owns(other_input->arena, other->type));
    EXPECT_FALSE(arena_owns(input->arena, other->type));
    EXPECT_EQ(it2i(fn_index(first_item, key)), 42);
}

TEST_F(UICollectionStorageTest, RuntimeKeyMapDeletionPreservesItsShapeAndValues) {
    TypeMap recipe = EmptyMap;
    recipe.has_spread = true;
    Map* map = (Map*)gc_heap_calloc(gc, sizeof(Map), LMD_TYPE_MAP);
    ASSERT_NE(map, nullptr);
    map->type_id = LMD_TYPE_MAP;
    map->is_heap = true;
    map->type = &recipe;
    RootFrame roots(1);
    Rooted<Item> owner(roots, {.map = map});
    Item first = {.item = s2it(string_from_strview_arena(strview_init("first", 5), document_arena))};
    Item second = {.item = s2it(string_from_strview_arena(strview_init("second", 6), document_arena))};
    ASSERT_EQ(get_type_id(map_literal_put(owner.get(), first, {.item = i2it(1)})), LMD_TYPE_MAP);
    ASSERT_EQ(get_type_id(map_literal_put(owner.get(), second, {.item = i2it(2)})), LMD_TYPE_MAP);
    EXPECT_TRUE(((TypeMap*)owner.get().map->type)->is_transition_shared_shape);
    ASSERT_TRUE(map_shape_delete(owner.get().map, first.get_safe_string()));
    EXPECT_TRUE(((TypeMap*)owner.get().map->type)->has_spread);
    EXPECT_EQ(get_type_id(fn_index(owner.get(), first)), LMD_TYPE_NULL);
    EXPECT_EQ(it2i(fn_index(owner.get(), second)), 2);
}

static int external_destroy_calls = 0;
static uint16_t external_destroy_last_tag = 0;
static int decimal_destroy_calls = 0;
static bool decimal_destroy_had_payload = false;
static bool decimal_destroy_released_payload = false;
static int weak_clear_calls = 0;
static void* weak_clear_context = nullptr;
static int ephemeron_clear_calls = 0;
static uint64_t ephemeron_cleared_key = 0;

static void test_external_destroy(void* data, uint16_t type_tag) {
    external_destroy_calls++;
    external_destroy_last_tag = type_tag;
    *(void**)data = NULL;
}

static void observe_decimal_finalizer_bridge(void* data, uint16_t type_tag) {
    if (type_tag != LMD_TYPE_DECIMAL) {
        heap_gc_destroy_external_payload(data, type_tag);
        return;
    }
    Decimal* decimal = (Decimal*)data;
    decimal_destroy_calls++;
    decimal_destroy_had_payload = decimal_has_payload(decimal);
    heap_gc_destroy_external_payload(data, type_tag);
    decimal_destroy_released_payload = !decimal_has_payload(decimal);
}

static void test_weak_clear(uint64_t* slot, void* context) {
    weak_clear_calls++;
    weak_clear_context = context;
    EXPECT_EQ(*slot, 0u);
}

static void test_ephemeron_clear(uint64_t key, void* context) {
    ephemeron_clear_calls++;
    ephemeron_cleared_key = key;
    EXPECT_EQ(context, &ephemeron_clear_calls);
}

TEST(SideStackRootFrameTest, NestedFramesRestoreExactWatermarks) {
    Context runtime{};
    ASSERT_TRUE(lambda_side_stack_bind_for(&runtime));
    uint64_t* initial_top = runtime.side_root_top;

    LambdaRootFrame outer{};
    ASSERT_TRUE(lambda_root_frame_begin_for(&runtime, &outer, 3));
    ASSERT_EQ(runtime.side_root_top, initial_top + 3);
    for (size_t i = 0; i < 3; i++) {
        ASSERT_NE(lambda_root_frame_slot(&outer, i), nullptr);
        EXPECT_EQ(*lambda_root_frame_slot(&outer, i), 0u);
    }
    *lambda_root_frame_take_slot(&outer) = UINT64_C(0x1234);

    LambdaRootFrame inner{};
    ASSERT_TRUE(lambda_root_frame_begin_for(&runtime, &inner, 2));
    EXPECT_EQ(inner.watermark, initial_top + 3);
    EXPECT_EQ(runtime.side_root_top, initial_top + 5);
    lambda_root_frame_end(&inner);
    EXPECT_EQ(runtime.side_root_top, initial_top + 3);
    EXPECT_EQ(*lambda_root_frame_slot(&outer, 0), UINT64_C(0x1234));

    lambda_root_frame_end(&outer);
    EXPECT_EQ(runtime.side_root_top, initial_top);
    lambda_side_stack_reset_for(&runtime);
}

TEST(SideStackRootFrameTest, RecoveryCheckpointRestoresBothStacks) {
    Context runtime{};
    ASSERT_TRUE(lambda_side_stack_bind_for(&runtime));
    LambdaRecoveryCheckpoint checkpoint =
        lambda_recovery_checkpoint_capture_for(&runtime);
    ASSERT_TRUE(checkpoint.active);

    LambdaRootFrame roots{};
    ASSERT_TRUE(lambda_root_frame_begin_for(&runtime, &roots, 2));
    ASSERT_NE(lambda_side_number_alloc_for(&runtime), nullptr);
    EXPECT_NE(runtime.side_root_top, checkpoint.side_stack.root_top);
    EXPECT_NE(runtime.side_number_top, checkpoint.side_stack.number_top);

    lambda_recovery_checkpoint_restore_for(&runtime, &checkpoint);
    EXPECT_EQ(runtime.side_root_top, checkpoint.side_stack.root_top);
    EXPECT_EQ(runtime.side_number_top, checkpoint.side_stack.number_top);
    EXPECT_FALSE(checkpoint.active);
    lambda_side_stack_reset_for(&runtime);
}

TEST(SideStackRootFrameTest, RecoveryFramesRestoreNestedWatermarksAndRemainLifo) {
    Context runtime{};
    ASSERT_TRUE(lambda_side_stack_bind_for(&runtime));
    uint64_t* initial_root_top = runtime.side_root_top;
    uint64_t* initial_number_top = runtime.side_number_top;
    runtime.mir_return_lane = UINT64_C(0x1111);
    runtime.mir_bitcast_scratch = UINT64_C(0x2222);

    LambdaRecoveryFrame outer{};
    ASSERT_TRUE(lambda_recovery_frame_push_for(&runtime, &outer,
        LAMBDA_RECOVERY_CAP_EXECUTION_BOUNDARY));
    ASSERT_EQ(lambda_recovery_frame_current(), &outer);
    ASSERT_TRUE(lambda_recovery_frame_arm(&outer));

    ASSERT_NE(lambda_side_root_alloc_n_for(&runtime, 1), nullptr);
    ASSERT_NE(lambda_side_number_alloc_for(&runtime), nullptr);
    runtime.mir_return_lane = UINT64_C(0x3333);
    runtime.mir_bitcast_scratch = UINT64_C(0x4444);

    LambdaRecoveryFrame inner{};
    ASSERT_TRUE(lambda_recovery_frame_push_for(&runtime, &inner,
        LAMBDA_RECOVERY_CAP_LOCAL_FAULT));
    ASSERT_EQ(lambda_recovery_frame_current(), &inner);
    ASSERT_TRUE(lambda_recovery_frame_arm(&inner));
    ASSERT_TRUE(lambda_recovery_frame_prepare_fault(&inner,
        LAMBDA_FAULT_OUT_OF_MEMORY, ERR_TYPE_MISMATCH));

    ASSERT_NE(lambda_side_root_alloc_n_for(&runtime, 2), nullptr);
    ASSERT_NE(lambda_side_number_alloc_for(&runtime), nullptr);
    runtime.mir_return_lane = UINT64_C(0x5555);
    runtime.mir_bitcast_scratch = UINT64_C(0x6666);

    ASSERT_TRUE(lambda_recovery_frame_restore_landing(&inner));
    EXPECT_EQ(runtime.side_root_top, initial_root_top + 1);
    EXPECT_EQ(runtime.side_number_top, initial_number_top + 1);
    EXPECT_EQ(runtime.mir_return_lane, UINT64_C(0x3333));
    EXPECT_EQ(runtime.mir_bitcast_scratch, UINT64_C(0x4444));
    EXPECT_EQ(inner.state, LAMBDA_RECOVERY_FRAME_LANDED);
    ASSERT_NE(lambda_fault_record_error(&inner.fault), nullptr);
    EXPECT_EQ(inner.fault.reason, LAMBDA_FAULT_OUT_OF_MEMORY);

    EXPECT_FALSE(lambda_recovery_frame_pop(&outer));
    EXPECT_EQ(lambda_recovery_frame_current(), &inner);
    ASSERT_TRUE(lambda_recovery_frame_pop(&inner));
    EXPECT_EQ(lambda_recovery_frame_current(), &outer);

    ASSERT_TRUE(lambda_recovery_frame_restore_landing(&outer));
    EXPECT_EQ(runtime.side_root_top, initial_root_top);
    EXPECT_EQ(runtime.side_number_top, initial_number_top);
    EXPECT_EQ(runtime.mir_return_lane, UINT64_C(0x1111));
    EXPECT_EQ(runtime.mir_bitcast_scratch, UINT64_C(0x2222));
    ASSERT_TRUE(lambda_recovery_frame_pop(&outer));
    EXPECT_EQ(lambda_recovery_frame_current(), nullptr);
    lambda_side_stack_reset_for(&runtime);
}

TEST(SideStackRootFrameTest, HeapFramesSurviveNestedNonLocalLanding) {
    Context runtime{};
    ASSERT_TRUE(lambda_side_stack_bind_for(&runtime));
    uint64_t* initial_root_top = runtime.side_root_top;
    uint64_t* initial_number_top = runtime.side_number_top;

    LambdaRecoveryFrame* outer = lambda_recovery_frame_begin_for(
        &runtime, LAMBDA_RECOVERY_CAP_EXECUTION_BOUNDARY);
    ASSERT_NE(outer, nullptr);
    ASSERT_EQ(LAMBDA_RECOVERY_FRAME_SETJMP(outer), 0);
    ASSERT_TRUE(lambda_recovery_frame_arm(outer));

    ASSERT_NE(lambda_side_root_alloc_n_for(&runtime, 1), nullptr);
    ASSERT_NE(lambda_side_number_alloc_for(&runtime), nullptr);

    LambdaRecoveryFrame* inner = lambda_recovery_frame_begin_for(
        &runtime, LAMBDA_RECOVERY_CAP_EXECUTION_BOUNDARY);
    ASSERT_NE(inner, nullptr);
    if (LAMBDA_RECOVERY_FRAME_SETJMP(inner) == 0) {
        ASSERT_TRUE(lambda_recovery_frame_arm(inner));
        ASSERT_NE(lambda_side_root_alloc_n_for(&runtime, 2), nullptr);
        ASSERT_NE(lambda_side_number_alloc_for(&runtime), nullptr);
        inner->signal_fault_reason = LAMBDA_FAULT_STACK_OVERFLOW;
        inner->signal_armed = 0;
        LAMBDA_RECOVERY_FRAME_LONGJMP(inner);
    }

    ASSERT_TRUE(lambda_recovery_frame_restore_landing(inner));
    EXPECT_EQ(inner->fault.reason, LAMBDA_FAULT_STACK_OVERFLOW);
    EXPECT_EQ(runtime.side_root_top, initial_root_top + 1);
    EXPECT_EQ(runtime.side_number_top, initial_number_top + 1);
    ASSERT_TRUE(lambda_recovery_frame_end(inner));
    EXPECT_EQ(lambda_recovery_frame_current(), outer);
    EXPECT_TRUE(outer->signal_armed);

    ASSERT_TRUE(lambda_recovery_frame_restore_landing(outer));
    ASSERT_TRUE(lambda_recovery_frame_end(outer));
    EXPECT_EQ(lambda_recovery_frame_current(), nullptr);
    EXPECT_EQ(runtime.side_root_top, initial_root_top);
    EXPECT_EQ(runtime.side_number_top, initial_number_top);
    lambda_side_stack_reset_for(&runtime);
}

TEST(SideStackRootFrameTest, NativeRootFaultChoosesLocalThenOuterFrame) {
    Context runtime{};
    ASSERT_TRUE(lambda_side_stack_bind_for(&runtime));
    LambdaRecoveryFrame* outer = lambda_recovery_frame_begin_for(
        &runtime, LAMBDA_RECOVERY_CAP_EXECUTION_BOUNDARY);
    ASSERT_NE(outer, nullptr);

    if (LAMBDA_RECOVERY_FRAME_SETJMP(outer) == 0) {
        ASSERT_TRUE(lambda_recovery_frame_arm(outer));
        LambdaRecoveryFrame* inner = lambda_recovery_frame_begin_for(
            &runtime, LAMBDA_RECOVERY_CAP_LOCAL_FAULT);
        ASSERT_NE(inner, nullptr);
        if (LAMBDA_RECOVERY_FRAME_SETJMP(inner) == 0) {
            ASSERT_TRUE(lambda_recovery_frame_arm(inner));
            lambda_root_frame_overflow_error();
            ADD_FAILURE() << "root-frame fault returned instead of landing";
        }

        ASSERT_TRUE(lambda_recovery_frame_restore_landing(inner));
        uint64_t caught = lambda_recovery_frame_static_fault_item(inner);
        ASSERT_EQ(caught >> 56, LMD_TYPE_ERROR);
        LambdaError* caught_error = (LambdaError*)(uintptr_t)(caught &
            UINT64_C(0x00FFFFFFFFFFFFFF));
        ASSERT_NE(caught_error, nullptr);
        EXPECT_EQ(caught_error->code, ERR_STACK_OVERFLOW);
        EXPECT_EQ(inner->fault.reason, LAMBDA_FAULT_SIDE_STACK_EXHAUSTION);
        ASSERT_TRUE(lambda_recovery_frame_end(inner));
        EXPECT_EQ(lambda_recovery_frame_current(), outer);
        EXPECT_TRUE(outer->signal_armed);

        // The inner frame was popped before handling its fault. A new origin
        // therefore reaches the still-armed outer target exactly once.
        lambda_root_frame_overflow_error();
        ADD_FAILURE() << "outer root-frame fault returned instead of landing";
    }

    ASSERT_TRUE(lambda_recovery_frame_restore_landing(outer));
    EXPECT_EQ(outer->fault.reason, LAMBDA_FAULT_SIDE_STACK_EXHAUSTION);
    ASSERT_TRUE(lambda_recovery_frame_end(outer));
    EXPECT_EQ(lambda_recovery_frame_current(), nullptr);
    lambda_side_stack_reset_for(&runtime);
}

TEST(SideStackRootFrameTest, TransactionBarrierWinsOverInnerLocalFault) {
    Context runtime{};
    ASSERT_TRUE(lambda_side_stack_bind_for(&runtime));
    uint64_t* initial_root_top = runtime.side_root_top;

    LambdaRecoveryFrame* transaction = lambda_recovery_frame_begin_for(
        &runtime, LAMBDA_RECOVERY_CAP_TRANSACTION_BARRIER);
    ASSERT_NE(transaction, nullptr);
    if (LAMBDA_RECOVERY_FRAME_SETJMP(transaction) == 0) {
        ASSERT_TRUE(lambda_recovery_frame_arm(transaction));
        ASSERT_NE(lambda_side_root_alloc_n_for(&runtime, 1), nullptr);

        LambdaRecoveryFrame* local = lambda_recovery_frame_begin_for(
            &runtime, LAMBDA_RECOVERY_CAP_LOCAL_FAULT);
        ASSERT_NE(local, nullptr);
        if (LAMBDA_RECOVERY_FRAME_SETJMP(local) == 0) {
            ASSERT_TRUE(lambda_recovery_frame_arm(local));
            // A module/guest transaction must retire the inner handler before
            // it can observe a fault from work whose epilogue was skipped.
            // Equality-depth exhaustion is an ordinary language completion;
            // use the native side-stack fault here because this test verifies
            // transaction-barrier landing, not language error transport.
            lambda_recovery_frame_raise_local_fault(
                LAMBDA_FAULT_SIDE_STACK_EXHAUSTION, ERR_TYPE_MISMATCH);
            ADD_FAILURE() << "transaction-owned fault returned instead of landing";
        }
        ADD_FAILURE() << "inner local frame landed across transaction barrier";
    }

    ASSERT_TRUE(lambda_recovery_frame_restore_landing(transaction));
    EXPECT_EQ(transaction->fault.reason, LAMBDA_FAULT_SIDE_STACK_EXHAUSTION);
    EXPECT_EQ(transaction->fault.prior_error_code, ERR_TYPE_MISMATCH);
    EXPECT_EQ(runtime.side_root_top, initial_root_top);
    EXPECT_EQ(lambda_recovery_frame_current(), transaction);
    ASSERT_TRUE(lambda_recovery_frame_end(transaction));
    EXPECT_EQ(lambda_recovery_frame_current(), nullptr);
    lambda_side_stack_reset_for(&runtime);
}

TEST(SideStackRootFrameTest, StaticFaultOriginsLandWithoutAllocating) {
    static const LambdaFaultReason reasons[] = {
        LAMBDA_FAULT_OUT_OF_MEMORY,
        LAMBDA_FAULT_SIDE_STACK_EXHAUSTION,
        LAMBDA_FAULT_RUNTIME_BOUNDARY_DEFECT,
    };
    Context runtime{};
    ASSERT_TRUE(lambda_side_stack_bind_for(&runtime));

    for (LambdaFaultReason reason : reasons) {
        LambdaRecoveryFrame* frame = lambda_recovery_frame_begin_for(
            &runtime, LAMBDA_RECOVERY_CAP_LOCAL_FAULT);
        ASSERT_NE(frame, nullptr);
        if (LAMBDA_RECOVERY_FRAME_SETJMP(frame) == 0) {
            ASSERT_TRUE(lambda_recovery_frame_arm(frame));
            lambda_recovery_frame_raise_fault(reason, ERR_TYPE_MISMATCH);
            ADD_FAILURE() << "fault origin returned instead of landing";
        }
        ASSERT_TRUE(lambda_recovery_frame_restore_landing(frame));
        EXPECT_EQ(frame->fault.reason, reason);
        EXPECT_EQ(frame->fault.prior_error_code, ERR_TYPE_MISMATCH);
        EXPECT_TRUE(frame->fault.error.is_static);
        ASSERT_TRUE(lambda_recovery_frame_end(frame));
        EXPECT_EQ(lambda_recovery_frame_current(), nullptr);
    }
    lambda_side_stack_reset_for(&runtime);
}

TEST(SideStackRootFrameTest, OversizedFrameFailsWithoutAdvancingWatermark) {
    Context runtime{};
    ASSERT_TRUE(lambda_side_stack_bind_for(&runtime));
    uint64_t* initial_top = runtime.side_root_top;
    LambdaRootFrame roots{};
    size_t reserve_slots =
        LAMBDA_SIDE_ROOT_RESERVE_BYTES / sizeof(uint64_t);

    EXPECT_FALSE(lambda_root_frame_begin_for(&runtime, &roots,
        reserve_slots + 1));
    EXPECT_FALSE(roots.active);
    EXPECT_EQ(runtime.side_root_top, initial_top);
    lambda_side_stack_reset_for(&runtime);
}

TEST_F(GCHeapTest, SideRootAllocationZerosAndKeepsItemsAlive) {
    Context runtime{};
    ASSERT_TRUE(lambda_side_stack_bind_for(&runtime));
    LambdaSideStackSnapshot checkpoint = lambda_side_stack_snapshot_for(&runtime);
    uint64_t* roots = lambda_side_root_alloc_n_for(&runtime, 3);
    ASSERT_NE(roots, nullptr);
    EXPECT_EQ(runtime.side_root_top, checkpoint.root_top + 3);
    EXPECT_EQ(roots[0], 0u);
    EXPECT_EQ(roots[1], 0u);
    EXPECT_EQ(roots[2], 0u);

    void* object = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    ASSERT_NE(object, nullptr);
    roots[0] = string_item(object);

    LambdaRootFrame nested{};
    ASSERT_TRUE(lambda_root_frame_begin_for(&runtime, &nested, 2));
    EXPECT_EQ(runtime.side_root_top, checkpoint.root_top + 5);
    gc_collect_with_root_region(gc, NULL, 0, runtime.side_root_base,
        (int64_t)(runtime.side_root_top - runtime.side_root_base));
    EXPECT_TRUE(gc_is_managed(gc, object));
    EXPECT_EQ(gc->object_count, 1u);

    lambda_root_frame_end(&nested);
    EXPECT_EQ(runtime.side_root_top, checkpoint.root_top + 3);
    lambda_side_stack_restore_for(&runtime, checkpoint);
    gc_collect_with_root_region(gc, NULL, 0, runtime.side_root_base,
        (int64_t)(runtime.side_root_top - runtime.side_root_base));
    EXPECT_EQ(gc->object_count, 0u);

    // Reusing a committed extent must clear stale words before publishing the
    // fast-path watermark; precise GC scans every slot below the new top.
    uint64_t* reused = lambda_side_root_alloc_n_for(&runtime, 3);
    ASSERT_EQ(reused, roots);
    EXPECT_EQ(reused[0], 0u);
    EXPECT_EQ(reused[1], 0u);
    EXPECT_EQ(reused[2], 0u);
    lambda_side_stack_restore_for(&runtime, checkpoint);

    // A commit-boundary miss must retain the generic ensure path rather than
    // advancing beyond the Context's currently accessible region.
    runtime.side_root_commit_limit = runtime.side_root_top;
    uint64_t* after_ensure = lambda_side_root_alloc_n_for(&runtime, 1);
    ASSERT_NE(after_ensure, nullptr);
    EXPECT_EQ(after_ensure, checkpoint.root_top);
    EXPECT_GT(runtime.side_root_commit_limit, checkpoint.root_top);
    lambda_side_stack_restore_for(&runtime, checkpoint);
    lambda_side_stack_reset_for(&runtime);
}

TEST_F(UICollectionStorageTest, SideStackTrimmingPreservesLivePagesAndRegrowsBothRegions) {
    auto* owner = (Context*)&runtime;
    ASSERT_TRUE(lambda_side_stack_bind_for(owner));
    uint64_t* roots = lambda_side_root_alloc_n_for(owner, 1);
    uint64_t* number = lambda_side_number_alloc_for(owner);
    ASSERT_NE(roots, nullptr);
    ASSERT_NE(number, nullptr);
    void* kept = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    void* unrooted = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    ASSERT_NE(kept, nullptr);
    ASSERT_NE(unrooted, nullptr);
    roots[0] = string_item(kept);
    number[0] = string_item(unrooted);
    LambdaSideStackSnapshot live = lambda_side_stack_snapshot_for(owner);
    const size_t slots = 128u * 1024u / sizeof(uint64_t);
    ASSERT_NE(lambda_side_root_alloc_n_for(owner, slots), nullptr);
    ASSERT_TRUE(lambda_side_stack_ensure_for(owner, 0, slots));
    runtime.side_number_top += slots;
    runtime.side_number_top[-1] = UINT64_C(0x12345678);

    lambda_side_stack_restore_for(owner, live);
    lambda_side_stack_decommit_unused();
#ifndef __EMSCRIPTEN__
    EXPECT_LT(runtime.side_root_commit_limit, runtime.side_root_limit);
    EXPECT_LT(runtime.side_number_commit_limit, runtime.side_number_limit);
#endif
    EXPECT_GE(runtime.side_root_commit_limit, live.root_top);
    EXPECT_GE(runtime.side_number_commit_limit, live.number_top);
    uint64_t* trimmed = runtime.side_root_commit_limit;
    heap_gc_collect();
    EXPECT_EQ(runtime.side_root_commit_limit, trimmed);
    EXPECT_TRUE(gc_is_managed(gc, kept));
    EXPECT_EQ(gc->object_count, 1u); // number words never become roots

    uint64_t* grown = lambda_side_root_alloc_n_for(owner, slots);
    ASSERT_NE(grown, nullptr);
    EXPECT_EQ(grown[slots - 1], 0u);
    ASSERT_TRUE(lambda_side_stack_ensure_for(owner, 0, slots));
    runtime.side_number_top += slots;
    runtime.side_number_top[-1] = UINT64_C(0x87654321);
    heap_gc_collect();
    EXPECT_EQ(roots[0], string_item(kept));
    EXPECT_TRUE(gc_is_managed(gc, kept));
    EXPECT_EQ(runtime.side_number_top[-1], UINT64_C(0x87654321));
    lambda_side_stack_reset_for(owner);
}

// JSCU12: the one growable rooted vector. Blocks are address-stable across
// growth, registered before their first Item is published, cleared on pop,
// dropped and re-registered when the owning heap is replaced, and released
// on destroy.
TEST_F(GCHeapTest, RootVectorRejectsFailedRangeRegistrationBeforePublishingItems) {
    EvalContext runtime{};
    Heap heap{};
    heap.gc = gc;
    heap.generation = 1;
    runtime.heap = &heap;
    RootVector values;
    root_vector_init(&values, (Context*)&runtime, "registration failure");
    Item value = {.item = string_item(make_string("registered-only"))};

    // vector metadata and its first block succeed; the registry growth fails.
    memtrack_fault_inject(2);
    bool pushed = root_vector_push(&values, value);
    memtrack_fault_clear();
    EXPECT_FALSE(pushed);
    EXPECT_EQ(root_vector_count(&values), 0);
    EXPECT_EQ(gc->root_range_count, 0);
    if (pushed) {
        root_vector_destroy(&values);
        return;
    }

    ASSERT_TRUE(root_vector_push(&values, value));
    gc_collect_with_root_region(gc, NULL, 0, NULL, 0);
    EXPECT_EQ(gc->object_count, 1u);
    root_vector_destroy(&values);
    gc_collect_with_root_region(gc, NULL, 0, NULL, 0);
    EXPECT_EQ(gc->object_count, 0u);
}

TEST_F(GCHeapTest, RootVectorRollsBackPartialRegistrationAfterHeapReplacement) {
    EvalContext runtime{};
    Heap heap{};
    heap.gc = gc;
    heap.generation = 1;
    runtime.heap = &heap;
    RootVector values;
    root_vector_init(&values, (Context*)&runtime, "replacement registration failure");
    for (int i = 0; i <= 2 * ROOT_VECTOR_BLOCK_SLOTS; i++) {
        ASSERT_TRUE(root_vector_push(&values, ItemNull));
    }
    gc_heap_t* replacement = gc_heap_create();
    ASSERT_NE(replacement, nullptr);
    heap.gc = replacement;
    heap.generation = 2;
    // the first retained block registers; growth for the second block fails.
    replacement->root_ranges = (gc_root_range_t*)mem_calloc(1, sizeof(gc_root_range_t), MEM_CAT_EVAL);
    ASSERT_NE(replacement->root_ranges, nullptr);
    replacement->root_range_capacity = 1;
    Item value = {.item = string_item(gc_heap_alloc(replacement, 32, LMD_TYPE_STRING))};
    memtrack_fault_inject(0);
    bool pushed = root_vector_push(&values, value);
    memtrack_fault_clear();
    EXPECT_FALSE(pushed);
    EXPECT_EQ(root_vector_count(&values), 0);
    EXPECT_EQ(replacement->root_range_count, 0);
    EXPECT_EQ(values.heap_generation, 0u);
    if (!pushed) {
        ASSERT_TRUE(root_vector_push(&values, value));
        EXPECT_EQ(replacement->root_range_count, 3);
        gc_collect_with_root_region(replacement, NULL, 0, NULL, 0);
        EXPECT_EQ(replacement->object_count, 1u);
    }
    root_vector_destroy(&values);
    EXPECT_EQ(replacement->root_range_count, 0);
    gc_collect_with_root_region(replacement, NULL, 0, NULL, 0);
    EXPECT_EQ(replacement->object_count, 0u);
    gc_heap_destroy(replacement);
}

TEST_F(GCHeapTest, RootVectorGrowsAddressStableAndFollowsHeapReplacement) {
    EvalContext runtime{};
    Heap heap{};
    heap.gc = gc;
    heap.generation = 1;
    runtime.heap = &heap;

    RootVector v;
    root_vector_init(&v, (Context*)&runtime, "gtest");
    int ranges_before = gc->root_range_count;
    const int64_t n = 3 * ROOT_VECTOR_BLOCK_SLOTS + 5;   // spans four blocks
    Item* first = nullptr;
    for (int64_t i = 0; i < n; i++) {
        void* object = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
        ASSERT_NE(object, nullptr);
        Item value;
        value.item = string_item(object);
        ASSERT_TRUE(root_vector_push(&v, value));
        if (i == 0) first = root_vector_at(&v, 0);
    }
    EXPECT_EQ(root_vector_count(&v), n);
    EXPECT_EQ(root_vector_high_water(&v), n);
    EXPECT_EQ(gc->root_range_count, ranges_before + 4);
    // growth never moved the first block
    EXPECT_EQ(root_vector_at(&v, 0), first);
    EXPECT_EQ(root_vector_at(&v, n), nullptr);

    // the registered blocks are the only roots: everything survives
    gc_collect_with_root_region(gc, NULL, 0, NULL, 0);
    EXPECT_EQ(gc->object_count, (size_t)n);

    // pop clears the vacated slot, so the popped object is collectable
    root_vector_pop(&v);
    EXPECT_EQ(root_vector_count(&v), n - 1);
    gc_collect_with_root_region(gc, NULL, 0, NULL, 0);
    EXPECT_EQ(gc->object_count, (size_t)(n - 1));

    // shrink drops a tail of Items the same way
    root_vector_shrink(&v, 10);
    EXPECT_EQ(root_vector_count(&v), 10);
    gc_collect_with_root_region(gc, NULL, 0, NULL, 0);
    EXPECT_EQ(gc->object_count, 10u);

    // a heap replacement retires every Item; observing it is allocation-free
    // (no registration yet), and the next push re-registers the retained
    // blocks with the live heap before publishing
    gc_heap_t* gc2 = gc_heap_create();
    ASSERT_NE(gc2, nullptr);
    heap.gc = gc2;
    heap.generation = 2;
    EXPECT_EQ(root_vector_count(&v), 0);
    EXPECT_EQ(gc2->root_range_count, 0);
    void* object2 = gc_heap_alloc(gc2, 32, LMD_TYPE_STRING);
    ASSERT_NE(object2, nullptr);
    Item value2;
    value2.item = string_item(object2);
    ASSERT_TRUE(root_vector_push(&v, value2));
    EXPECT_EQ(gc2->root_range_count, 4);
    EXPECT_EQ(root_vector_at(&v, 0), first);   // the retained block is reused
    gc_collect_with_root_region(gc2, NULL, 0, NULL, 0);
    EXPECT_EQ(gc2->object_count, 1u);

    // destroy unregisters from the live heap and frees the blocks
    root_vector_destroy(&v);
    EXPECT_EQ(gc2->root_range_count, 0);
    EXPECT_EQ(root_vector_count(&v), 0);
    gc_heap_destroy(gc2);
}

// Fixed realm records use the same RootVector owner as growable collections;
// the external span must remain precise while values are published and reset.
TEST_F(GCHeapTest, RootVectorBindsExternalSpan) {
    EvalContext runtime{};
    Heap heap{};
    heap.gc = gc;
    heap.generation = 1;
    runtime.heap = &heap;

    Item slots[2] = {};
    RootVector v;
    root_vector_init(&v, (Context*)&runtime, "external-gtest");
    root_vector_bind_external(&v, (Context*)&runtime, slots, 2,
        "external-gtest");
    memtrack_fault_inject(0);
    bool registered = root_vector_ensure_external(&v);
    memtrack_fault_clear();
    EXPECT_FALSE(registered);
    EXPECT_EQ(v.heap_generation, 0u);
    EXPECT_EQ(gc->root_range_count, 0);
    EXPECT_EQ(root_vector_external_at(&v, 0), nullptr);
    ASSERT_TRUE(root_vector_ensure_external(&v));
    void* object = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    ASSERT_NE(object, nullptr);
    slots[0].item = string_item(object);
    EXPECT_EQ(root_vector_external_at(&v, 0), &slots[0]);
    EXPECT_EQ(root_vector_external_at(&v, 2), nullptr);
    gc_collect_with_root_region(gc, NULL, 0, NULL, 0);
    EXPECT_EQ(gc->object_count, 1u);

    gc_heap_t* gc2 = gc_heap_create();
    ASSERT_NE(gc2, nullptr);
    heap.gc = gc2;
    heap.generation = 2;
    EXPECT_EQ(root_vector_external_at(&v, 0), nullptr);
    EXPECT_EQ(gc2->root_range_count, 0);
    ASSERT_TRUE(root_vector_ensure_external(&v));
    object = gc_heap_alloc(gc2, 32, LMD_TYPE_STRING);
    ASSERT_NE(object, nullptr);
    slots[0].item = string_item(object);
    gc_collect_with_root_region(gc2, NULL, 0, NULL, 0);
    EXPECT_EQ(gc2->object_count, 1u);
    root_vector_clear_external(&v);
    gc_collect_with_root_region(gc2, NULL, 0, NULL, 0);
    EXPECT_EQ(gc2->object_count, 0u);
    root_vector_unbind_external(&v);
    EXPECT_EQ(gc2->root_range_count, 0);
    EXPECT_EQ(root_vector_external_at(&v, 0), nullptr);
    gc_heap_destroy(gc2);
}

// ============================================================================
// 1. Object Allocation and Tracking
// ============================================================================

TEST_F(GCHeapTest, AllocBasic) {
    void* ptr = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    ASSERT_NE(ptr, nullptr);
    EXPECT_EQ(gc->object_count, 1u);

    // verify header
    gc_header_t* header = gc_get_header(ptr);
    ASSERT_NE(header, nullptr);
    EXPECT_EQ(header->type_tag, LMD_TYPE_STRING);
    EXPECT_EQ(header->mark_epoch, 0);
    EXPECT_EQ(header->gc_flags, 0);
    EXPECT_EQ(header->alloc_size, 32u);
}

TEST_F(GCHeapTest, CallocZeroed) {
    void* ptr = gc_heap_calloc(gc, 64, LMD_TYPE_ARRAY);
    ASSERT_NE(ptr, nullptr);

    // verify memory is zeroed
    uint8_t* bytes = (uint8_t*)ptr;
    for (int i = 0; i < 64; i++) {
        EXPECT_EQ(bytes[i], 0) << "byte " << i << " not zero";
    }
}

TEST_F(GCHeapTest, AllocMultiple) {
    void* a = gc_heap_alloc(gc, 16, LMD_TYPE_STRING);
    void* b = gc_heap_alloc(gc, 48, LMD_TYPE_STRING);
    void* c = gc_heap_alloc(gc, 128, LMD_TYPE_ARRAY);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(gc->object_count, 3u);

    // verify all_objects linked list
    gc_header_t* h = gc->all_objects;
    int count = 0;
    while (h) { count++; h = h->next; }
    EXPECT_EQ(count, 3);
}

TEST_F(GCHeapTest, OwnershipQuery) {
    void* ptr = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    ASSERT_NE(ptr, nullptr);
    EXPECT_TRUE(gc_is_managed(gc, ptr));

    // random pointer should NOT be managed
    int dummy;
    EXPECT_FALSE(gc_is_managed(gc, &dummy));
}

TEST_F(GCHeapTest, ObjectInteriorPointerNotManaged) {
    void* ptr = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    ASSERT_NE(ptr, nullptr);

    EXPECT_TRUE(gc_is_managed(gc, ptr));
    EXPECT_FALSE(gc_is_managed(gc, (uint8_t*)ptr + 8));
}

TEST_F(GCHeapTest, OwnershipTracksFreshSlotsAfterRepeatedRangeQueries) {
    gc_object_zone_t* zone = gc->object_zone;
    void* first = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    ASSERT_NE(first, nullptr);
    gc_object_slab_t* slab = zone->fresh_slabs[gc_object_zone_class_index(32)];
    ASSERT_NE(slab, nullptr);
    uint8_t* next = slab->base + slab->next_fresh * slab->slot_size + sizeof(gc_header_t);
    EXPECT_TRUE(gc_object_zone_owns(zone, first));
    EXPECT_FALSE(gc_object_zone_owns(zone, next));
    EXPECT_FALSE(gc_is_managed(gc, next));
    EXPECT_FALSE(gc_object_zone_owns(zone, (uint8_t*)first + 1));

    // a remembered range must still consult the current allocation watermark.
    ASSERT_EQ(gc_heap_alloc(gc, 32, LMD_TYPE_STRING), next);
    EXPECT_TRUE(gc_object_zone_owns(zone, next));
    EXPECT_TRUE(gc_is_managed(gc, next));
    EXPECT_FALSE(gc_object_zone_owns(zone, next - sizeof(gc_header_t)));
    EXPECT_FALSE(gc_object_zone_owns(zone, next + 1));

    void* foreign = nullptr;
    ASSERT_NE(gc->bump_blocks, nullptr);
    EXPECT_FALSE(gc_object_zone_owns_or_foreign(zone,
        gc->bump_blocks->base + sizeof(gc_header_t), &foreign));
    EXPECT_EQ(foreign, gc->bump_blocks);
    EXPECT_TRUE(gc_object_zone_owns(zone, first));
}

TEST_F(GCHeapTest, SweptBumpSlotsReuseAcrossAllSmallAllocationPaths) {
    const size_t requested = 33;
    int cls = gc_object_zone_class_index(requested);
    size_t class_size = gc_object_zone_class_size(cls);
    size_t slot_size = sizeof(gc_header_t) + class_size;
    void* first = gc_heap_bump_alloc(gc, slot_size, requested, LMD_TYPE_STRING, cls);
    ASSERT_NE(first, nullptr);
    ASSERT_TRUE(gc_get_header(first)->gc_flags & GC_FLAG_BUMP);
    ((uint8_t*)first)[class_size - 1] = 0xA5;
    uint8_t* high_water = gc->bump_cursor;

    gc_collect(gc, nullptr, 0);
    EXPECT_EQ(gc->object_count, 0u);
    EXPECT_EQ(gc->total_allocated, 0u);
    EXPECT_TRUE(gc_get_header(first)->gc_flags & GC_FLAG_FREED);
    gc_mark_item(gc, string_item(first));
    EXPECT_EQ(gc_get_header(first)->mark_epoch, 0);
    // Reuse must also preserve the allocation-replay ownership fallback.
    mem_free(gc->bump_blocks->alloc_bits);
    gc->bump_blocks->alloc_bits = nullptr;

    void* known = gc_heap_calloc_class(gc, requested + 1, LMD_TYPE_STRING, cls);
    ASSERT_EQ(known, first);
    EXPECT_TRUE(gc_get_header(known)->gc_flags & GC_FLAG_BUMP);
    EXPECT_TRUE(gc_is_managed(gc, known));
    EXPECT_FALSE(gc_is_managed(gc, (uint8_t*)known + 1));
    for (size_t i = 0; i < class_size; i++) EXPECT_EQ(((uint8_t*)known)[i], 0);
    uint64_t root = string_item(known);
    gc_collect(gc, &root, 1);
    EXPECT_EQ(gc->object_count, 1u);
    EXPECT_EQ(gc->total_allocated, sizeof(gc_header_t) + requested + 1);

    gc_collect(gc, nullptr, 0);
    void* generic = gc_heap_calloc(gc, requested + 2, LMD_TYPE_STRING);
    ASSERT_EQ(generic, first);
    EXPECT_TRUE(gc_get_header(generic)->gc_flags & GC_FLAG_BUMP);
    gc_heap_pool_free(gc, generic);
    EXPECT_EQ(gc->object_count, 0u);
    gc_collect(gc, nullptr, 0);

    void* bumped = gc_heap_bump_alloc(gc, slot_size, requested,
        LMD_TYPE_STRING, cls);
    ASSERT_EQ(bumped, first);
    EXPECT_TRUE(gc_get_header(bumped)->gc_flags & GC_FLAG_BUMP);
    EXPECT_EQ(gc->bump_cursor, high_water);
    gc_collect(gc, nullptr, 0);
    EXPECT_EQ(gc->total_allocated, 0u);
    EXPECT_EQ(gc->object_zone->total_slots_allocated,
        gc->object_zone->total_slots_freed);
}

TEST_F(GCHeapTest, RepeatedBumpBurstsKeepTheirInitialStorageBound) {
    uint64_t roots[2] = {};
    const size_t live_sizes[2] = {31, 127};
    size_t live_bytes = 0;
    for (int i = 0; i < 2; i++) {
        int cls = gc_object_zone_class_index(live_sizes[i]);
        void* value = gc_heap_bump_alloc(gc,
            sizeof(gc_header_t) + gc_object_zone_class_size(cls),
            live_sizes[i], LMD_TYPE_STRING, cls);
        ASSERT_NE(value, nullptr);
        roots[i] = string_item(value);
        live_bytes += sizeof(gc_header_t) + live_sizes[i];
    }

    gc_bump_block_t* initial_head = nullptr;
    uint8_t* initial_cursor = nullptr;
    for (int round = 0; round < 64; round++) {
        for (int i = 0; i < 256; i++) {
            int cls = (i + round) % GC_NUM_SIZE_CLASSES;
            size_t size = gc_object_zone_class_size(cls);
            ASSERT_NE(gc_heap_bump_alloc(gc, sizeof(gc_header_t) + size,
                size - 1, LMD_TYPE_STRING, cls), nullptr);
        }
        gc_collect(gc, roots, 2);
        EXPECT_EQ(gc->object_count, 2u);
        EXPECT_EQ(gc->total_allocated, live_bytes);
        if (round == 0) {
            initial_head = gc->bump_blocks;
            initial_cursor = gc->bump_cursor;
        } else {
            EXPECT_EQ(gc->bump_blocks, initial_head);
            EXPECT_EQ(gc->bump_cursor, initial_cursor);
        }
        EXPECT_TRUE(gc_is_managed(gc,
            (void*)(uintptr_t)(roots[0] & UINT64_C(0x00FFFFFFFFFFFFFF))));
    }
}

TEST_F(GCHeapTest, BumpAllocationBitmapMarksOnlyExactAllocatedSlots) {
    int small_cls = gc_object_zone_class_index(32);
    int large_cls = gc_object_zone_class_index(GC_LARGE_OBJECT_THRESHOLD);
    ASSERT_GE(small_cls, 0);
    ASSERT_GE(large_cls, 0);

    size_t small_slot_size =
        sizeof(gc_header_t) + gc_object_zone_class_size(small_cls);
    size_t large_slot_size =
        sizeof(gc_header_t) + gc_object_zone_class_size(large_cls);
    void* first = gc_heap_bump_alloc(gc, small_slot_size, 32,
        LMD_TYPE_STRING, small_cls);
    void* second = gc_heap_bump_alloc(gc, large_slot_size,
        GC_LARGE_OBJECT_THRESHOLD, LMD_TYPE_STRING, large_cls);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_TRUE(gc->bump_blocks);
    ASSERT_TRUE(gc->bump_blocks->alloc_bits);

    gc_header_t* first_header = gc_get_header(first);
    gc_header_t* second_header = gc_get_header(second);
    ASSERT_TRUE(first_header->gc_flags & GC_FLAG_BUMP);
    ASSERT_TRUE(second_header->gc_flags & GC_FLAG_BUMP);

    gc_mark_item(gc, string_item(first));
    EXPECT_EQ(first_header->mark_epoch, gc->mark_epoch);
    EXPECT_EQ(second_header->mark_epoch, 0);
    first_header->mark_epoch = 0;

    gc_mark_item(gc, string_item(second));
    EXPECT_EQ(first_header->mark_epoch, 0);
    EXPECT_EQ(second_header->mark_epoch, gc->mark_epoch);
    second_header->mark_epoch = 0;

    // Range membership is insufficient: arbitrary data words can point into a
    // bump block, so marking must accept only bitmap-recorded user addresses.
    gc_mark_item(gc, string_item((uint8_t*)first + GC_BUMP_GRANULE));
    EXPECT_EQ(first_header->mark_epoch, 0);
    EXPECT_EQ(second_header->mark_epoch, 0);

    uint8_t* unused_user = gc->bump_cursor + sizeof(gc_header_t);
    ASSERT_LT(unused_user, gc->bump_end);
    gc_mark_item(gc, string_item(unused_user));
    EXPECT_EQ(first_header->mark_epoch, 0);
    EXPECT_EQ(second_header->mark_epoch, 0);
    EXPECT_FALSE(gc_is_managed(gc, unused_user));
}

TEST_F(GCHeapTest, LargeObjectSetSurvivesGrowthAndBackwardShiftDeletion) {
    const int object_count = 512;
    void** objects = (void**)calloc((size_t)object_count, sizeof(void*));
    uint64_t* roots = (uint64_t*)calloc((size_t)object_count, sizeof(uint64_t));
    ASSERT_NE(objects, nullptr);
    ASSERT_NE(roots, nullptr);

    for (int i = 0; i < object_count; i++) {
        objects[i] = gc_heap_alloc(gc, GC_LARGE_OBJECT_THRESHOLD + 64,
            LMD_TYPE_STRING);
        ASSERT_NE(objects[i], nullptr);
        roots[i] = string_item(objects[i]);
    }

    gc_tune_stats_t grown = gc_heap_get_tune_stats(gc);
    EXPECT_EQ(gc->large_objects.count, (size_t)object_count);
    EXPECT_EQ(grown.large_add_calls, (uint64_t)object_count);
    EXPECT_EQ(grown.large_peak_count, (size_t)object_count);
    EXPECT_GT(grown.large_rehashes, 1u);
    EXPECT_EQ(gc->large_objects.capacity &
        (gc->large_objects.capacity - 1), 0u);

    // Marking every exact pointer proves all entries remain discoverable after
    // rehashing; an interior address must never match the exact-pointer set.
    for (int i = 0; i < object_count; i++) {
        gc_header_t* header = gc_get_header(objects[i]);
        gc_mark_item(gc, roots[i]);
        EXPECT_EQ(header->mark_epoch, gc->mark_epoch) << "large object " << i;
        header->mark_epoch = 0;

        uint64_t interior = string_item((uint8_t*)objects[i] + 8);
        gc_mark_item(gc, interior);
        EXPECT_EQ(header->mark_epoch, 0) << "interior pointer " << i;
    }

    // Deleting alternating entries creates holes throughout probe clusters.
    // Backward-shift deletion must preserve lookup for every surviving entry.
    for (int i = 0; i < object_count; i += 2) {
        gc_heap_pool_free(gc, objects[i]);
        roots[i] = 0;
    }
    gc_register_root_range(gc, roots, object_count);
    gc_collect(gc, NULL, 0);

    EXPECT_EQ(gc->large_objects.count, (size_t)object_count / 2);
    EXPECT_EQ(gc->object_count, (size_t)object_count / 2);
    gc_tune_stats_t compacted = gc_heap_get_tune_stats(gc);
    EXPECT_EQ(compacted.large_remove_calls, (uint64_t)object_count / 2);
    EXPECT_GT(compacted.large_find_calls, grown.large_find_calls);

    for (int i = 1; i < object_count; i += 2) {
        gc_header_t* header = gc_get_header(objects[i]);
        gc_mark_item(gc, roots[i]);
        EXPECT_EQ(header->mark_epoch, gc->mark_epoch) << "survivor " << i;
        header->mark_epoch = 0;
    }

    gc_unregister_root_range(gc, roots);
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->large_objects.count, 0u);
    EXPECT_EQ(gc->object_count, 0u);

    free(roots);
    free(objects);
}

TEST_F(GCHeapTest, ParallelSlabOwnersStayAlignedAcrossRangeGrowth) {
    static_assert(sizeof(gc_slab_range_t) == 2 * sizeof(void*),
        "slab-range search entries must stay cache-dense");

    const int allocation_count = 2048;
    void** objects = (void**)calloc((size_t)allocation_count, sizeof(void*));
    ASSERT_NE(objects, nullptr);

    // The 256-byte class has 32 slots per slab. This crosses the initial
    // 64-range capacity and exercises paired growth/insertion of both arrays.
    for (int i = 0; i < allocation_count; i++) {
        objects[i] = gc_heap_alloc(gc, GC_LARGE_OBJECT_THRESHOLD,
            LMD_TYPE_STRING);
        ASSERT_NE(objects[i], nullptr);
    }

    gc_object_zone_t* zone = gc->object_zone;
    ASSERT_NE(zone, nullptr);
    EXPECT_GT(zone->range_count, (size_t)GC_INITIAL_RANGE_CAPACITY);
    ASSERT_NE(zone->slab_ranges, nullptr);
    ASSERT_NE(zone->range_owners, nullptr);

    size_t non_slab_ranges = 0;
    for (size_t i = 0; i < zone->range_count; i++) {
        const gc_slab_range_t* range = &zone->slab_ranges[i];
        if (i > 0) EXPECT_LE(zone->slab_ranges[i - 1].base, range->base);
        EXPECT_LT(range->base, range->end);

        gc_object_slab_t* slab = zone->range_owners[i].slab;
        if (!slab) {
            non_slab_ranges++;
            EXPECT_FALSE(gc_object_zone_owns(zone,
                range->base + sizeof(gc_header_t)));
            // a heap bump block hands itself back from the same range search
            void* foreign = nullptr;
            EXPECT_FALSE(gc_object_zone_owns_or_foreign(zone,
                range->base + sizeof(gc_header_t), &foreign));
            EXPECT_EQ(foreign, zone->range_owners[i].foreign);
            EXPECT_NE(foreign, nullptr);
            continue;
        }
        EXPECT_EQ(slab->base, range->base);
        EXPECT_EQ(slab->base + slab->slot_size * slab->slot_count,
            range->end);
        if (slab->next_fresh > 0) {
            uint8_t* first_user = slab->base + sizeof(gc_header_t);
            EXPECT_TRUE(gc_object_zone_owns(zone, first_user));
            EXPECT_FALSE(gc_object_zone_owns(zone, first_user + 1));
            EXPECT_FALSE(gc_object_zone_owns(zone, slab->base));
            if (slab->next_fresh < slab->slot_count) {
                uint8_t* first_unallocated =
                    slab->base + slab->next_fresh * slab->slot_size +
                    sizeof(gc_header_t);
                EXPECT_FALSE(gc_object_zone_owns(zone, first_unallocated));
            }
        }
    }
    // The initial bump block is registered in the same sorted range index but
    // deliberately carries no slab owner.
    EXPECT_GE(non_slab_ranges, 1u);

    for (int i = 0; i < allocation_count; i++) {
        EXPECT_TRUE(gc_object_zone_owns(zone, objects[i]))
            << "allocated slot " << i;
    }

    free(objects);
}

TEST_F(GCHeapTest, RangeGrowthFailureIsAtomicAndReleasesUnregisteredSlab) {
    static_assert(sizeof(gc_slab_range_t) == 2 * sizeof(void*),
        "slab-range search entries must stay cache-dense");

    gc_object_zone_t* zone = gc->object_zone;
    ASSERT_NE(zone, nullptr);
    ASSERT_LT(zone->range_count, zone->range_capacity);

    // Fill the existing capacity without allocating so the next registration
    // must grow both parallel arrays.
    size_t filler_count = zone->range_capacity - zone->range_count;
    uint8_t* filler = (uint8_t*)calloc(filler_count + 2, 2);
    ASSERT_NE(filler, nullptr);
    for (size_t i = 0; i < filler_count; i++) {
        ASSERT_TRUE(gc_object_zone_register_range(zone, filler + i * 2, 1, nullptr));
    }
    ASSERT_EQ(zone->range_count, zone->range_capacity);

    gc_slab_range_t* ranges_before = zone->slab_ranges;
    gc_range_owner_t* owners_before = zone->range_owners;
    size_t count_before = zone->range_count;
    size_t capacity_before = zone->range_capacity;
    uint8_t* min_before = zone->min_addr;
    uint8_t* max_before = zone->max_addr;

    // Cover failure of each allocation in the paired resize. Neither attempt
    // may publish a new array, range, or bound.
    memtrack_fault_inject(0);
    EXPECT_FALSE(gc_object_zone_register_range(zone, filler + filler_count * 2, 1, nullptr));
    memtrack_fault_clear();
    EXPECT_EQ(zone->slab_ranges, ranges_before);
    EXPECT_EQ(zone->range_owners, owners_before);
    EXPECT_EQ(zone->range_count, count_before);
    EXPECT_EQ(zone->range_capacity, capacity_before);
    EXPECT_EQ(zone->min_addr, min_before);
    EXPECT_EQ(zone->max_addr, max_before);

    memtrack_fault_inject(1);
    EXPECT_FALSE(gc_object_zone_register_range(zone, filler + (filler_count + 1) * 2, 1, nullptr));
    memtrack_fault_clear();
    EXPECT_EQ(zone->slab_ranges, ranges_before);
    EXPECT_EQ(zone->range_owners, owners_before);
    EXPECT_EQ(zone->range_count, count_before);
    EXPECT_EQ(zone->range_capacity, capacity_before);
    EXPECT_EQ(zone->min_addr, min_before);
    EXPECT_EQ(zone->max_addr, max_before);

    // Exhaust a class's initial slab, then fail the second allocation of its
    // range-table resize. The failed slab must not be linked or counted.
    int cls = gc_object_zone_class_index(16);
    ASSERT_GE(cls, 0);
    gc_object_slab_t* initial_slab = zone->fresh_slabs[cls];
    ASSERT_NE(initial_slab, nullptr);
    for (size_t i = 0; i < initial_slab->slot_count; i++) {
        ASSERT_NE(gc_object_zone_alloc(zone, 16, LMD_TYPE_STRING, &gc->all_objects), nullptr);
    }
    ASSERT_EQ(initial_slab->next_fresh, initial_slab->slot_count);
    size_t slab_count_before = zone->slab_count;

    // VM reserve/commit and slab metadata consume five allocation-fault slots;
    // the sixth reaches the first range array and the seventh rejects its owner array.
    memtrack_fault_inject(6);
    EXPECT_EQ(gc_object_zone_alloc(zone, 16, LMD_TYPE_STRING, &gc->all_objects), nullptr);
    memtrack_fault_clear();
    EXPECT_EQ(zone->slabs[cls], initial_slab);
    EXPECT_EQ(zone->fresh_slabs[cls], initial_slab);
    EXPECT_EQ(zone->slab_count, slab_count_before);
    EXPECT_EQ(zone->slab_ranges, ranges_before);
    EXPECT_EQ(zone->range_owners, owners_before);
    EXPECT_EQ(zone->range_count, count_before);
    EXPECT_EQ(zone->range_capacity, capacity_before);

    free(filler);
}

TEST_F(GCHeapTest, ExternalPayloadFinalizerRunsDuringSweep) {
    external_destroy_calls = 0;
    external_destroy_last_tag = 0;
    gc->external_destroy = test_external_destroy;
    void* obj = gc_heap_calloc(gc, sizeof(void*), LMD_TYPE_BINARY);
    ASSERT_NE(obj, nullptr);
    *(void**)obj = obj;

    gc_collect(gc, NULL, 0);

    EXPECT_EQ(external_destroy_calls, 1);
    EXPECT_EQ(external_destroy_last_tag, LMD_TYPE_BINARY);
}

TEST_F(GCHeapTest, DecimalPayloadFinalizerReleasesMpdDuringSweep) {
    decimal_destroy_calls = 0;
    decimal_destroy_had_payload = false;
    decimal_destroy_released_payload = false;
    gc->external_destroy = observe_decimal_finalizer_bridge;
    Decimal* decimal = (Decimal*)gc_heap_calloc(gc, sizeof(Decimal),
        LMD_TYPE_DECIMAL);
    ASSERT_NE(decimal, nullptr);
    ASSERT_TRUE(decimal_take_mpd(decimal, DECIMAL_FIXED,
        decimal_parse_fixed_str("123.456")));
    EXPECT_EQ(decimal_mpd(decimal), &decimal->dec_val);
    EXPECT_NE(decimal->dec_val.flags & MPD_STATIC, 0);

    gc_collect(gc, NULL, 0);

    EXPECT_EQ(decimal_destroy_calls, 1);
    EXPECT_TRUE(decimal_destroy_had_payload);
    EXPECT_TRUE(decimal_destroy_released_payload);
    EXPECT_EQ(gc->object_count, 0u);
}

TEST_F(GCHeapTest, ExternalPayloadFinalizerRunsAtHeapTeardown) {
    external_destroy_calls = 0;
    external_destroy_last_tag = 0;
    gc->external_destroy = test_external_destroy;
    void* obj = gc_heap_calloc(gc, sizeof(void*), LMD_TYPE_BINARY);
    ASSERT_NE(obj, nullptr);
    *(void**)obj = obj;

    gc_heap_destroy(gc);
    gc = nullptr;

    EXPECT_EQ(external_destroy_calls, 1);
    EXPECT_EQ(external_destroy_last_tag, LMD_TYPE_BINARY);
}

TEST_F(GCHeapTest, ExplicitFinalizationDisarmsTeardownCallbacks) {
    external_destroy_calls = 0;
    external_destroy_last_tag = 0;
    gc->external_destroy = test_external_destroy;
    void* obj = gc_heap_calloc(gc, sizeof(void*), LMD_TYPE_BINARY);
    ASSERT_NE(obj, nullptr);
    *(void**)obj = obj;

    // explicit runtime finalization must leave heap teardown with no callback
    // armed, because the same external payload has already been destroyed.
    heap_finalize_gc_objects(gc);

    EXPECT_EQ(external_destroy_calls, 1);
    EXPECT_EQ(external_destroy_last_tag, LMD_TYPE_BINARY);

    gc_heap_destroy(gc);
    gc = nullptr;
    EXPECT_EQ(external_destroy_calls, 1);
}

// ============================================================================
// 2. Data Zone Allocation
// ============================================================================

TEST_F(GCHeapTest, DataZoneAlloc) {
    void* data = gc_data_alloc(gc, 256);
    ASSERT_NE(data, nullptr);
    EXPECT_TRUE(gc_is_nursery_data(gc, data));
    EXPECT_TRUE(gc_is_managed(gc, data));
}

TEST_F(GCHeapTest, DataZoneMultipleAllocs) {
    void* a = gc_data_alloc(gc, 64);
    void* b = gc_data_alloc(gc, 128);
    void* c = gc_data_alloc(gc, 256);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    ASSERT_NE(c, nullptr);

    // all should be nursery data
    EXPECT_TRUE(gc_is_nursery_data(gc, a));
    EXPECT_TRUE(gc_is_nursery_data(gc, b));
    EXPECT_TRUE(gc_is_nursery_data(gc, c));

    // pointers should be different
    EXPECT_NE(a, b);
    EXPECT_NE(b, c);
}

TEST_F(GCHeapTest, DataZoneReuseAfterPartialResetIsZeroed) {
    // reset must scrub the previously used prefix even when the most recent
    // allocation only touched a smaller prefix of the same block.
    uint8_t* large = (uint8_t*)gc_data_alloc(gc, 1024);
    ASSERT_NE(large, nullptr);
    memset(large, 0xA5, 1024);

    gc_data_zone_reset(gc->data_zone);

    uint8_t* small = (uint8_t*)gc_data_alloc(gc, 128);
    ASSERT_NE(small, nullptr);
    memset(small, 0x5A, 128);

    gc_data_zone_reset(gc->data_zone);

    uint8_t* reused = (uint8_t*)gc_data_alloc(gc, 1024);
    ASSERT_NE(reused, nullptr);
    for (int i = 0; i < 1024; i++) {
        EXPECT_EQ(reused[i], 0) << "byte " << i << " was not zeroed after partial reset";
    }
}

// ============================================================================
// 3. Root Registration
// ============================================================================

TEST_F(GCHeapTest, WeakSlotClearsDeadReferentBeforeSweep) {
    weak_clear_calls = 0;
    weak_clear_context = nullptr;
    uint64_t weak = string_item(make_string("weak"));
    int marker = 42;
    gc_register_weak(gc, &weak, test_weak_clear, &marker);

    gc_collect(gc, NULL, 0);

    EXPECT_EQ(weak, 0u);
    EXPECT_EQ(weak_clear_calls, 1);
    EXPECT_EQ(weak_clear_context, &marker);
    EXPECT_EQ(gc->weak_slot_count, 0);
}

TEST_F(GCHeapTest, WeakSlotPreservesStronglyReachableReferent) {
    weak_clear_calls = 0;
    uint64_t weak = string_item(make_string("reachable"));
    uint64_t root = weak;
    gc_register_root(gc, &root);
    gc_register_weak(gc, &weak, test_weak_clear, nullptr);

    gc_collect(gc, NULL, 0);

    EXPECT_NE(weak, 0u);
    EXPECT_EQ(weak_clear_calls, 0);
    gc_unregister_weak(gc, &weak);
    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, UnregisteredWeakSlotIsNotTouched) {
    weak_clear_calls = 0;
    uint64_t weak = string_item(make_string("unregistered"));
    gc_register_weak(gc, &weak, test_weak_clear, nullptr);
    gc_unregister_weak(gc, &weak);

    gc_collect(gc, NULL, 0);

    EXPECT_NE(weak, 0u);
    EXPECT_EQ(weak_clear_calls, 0);
}

TEST_F(GCHeapTest, EphemeronRetainsValueForReachableKey) {
    ephemeron_clear_calls = 0;
    uint64_t key = string_item(make_string("key"));
    uint64_t value = string_item(make_string("value"));
    uint64_t root = key;
    gc_register_root(gc, &root);
    ASSERT_TRUE(gc_register_ephemeron(gc, &key, &value,
        test_ephemeron_clear, &ephemeron_clear_calls));

    gc_collect(gc, NULL, 0);

    EXPECT_NE(key, 0u);
    EXPECT_NE(value, 0u);
    EXPECT_EQ(ephemeron_clear_calls, 0);
    EXPECT_EQ(gc->object_count, 2u);
    EXPECT_EQ(gc->ephemeron_count, 0);
    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, EphemeronClearsValueForDeadKey) {
    ephemeron_clear_calls = 0;
    ephemeron_cleared_key = 0;
    uint64_t key = string_item(make_string("dead-key"));
    uint64_t original_key = key;
    uint64_t value = string_item(make_string("dead-value"));
    ASSERT_TRUE(gc_register_ephemeron(gc, &key, &value,
        test_ephemeron_clear, &ephemeron_clear_calls));

    gc_collect(gc, NULL, 0);

    EXPECT_EQ(ephemeron_clear_calls, 1);
    EXPECT_EQ(ephemeron_cleared_key, original_key);
    EXPECT_EQ(key, 0u);
    EXPECT_EQ(value, 0u);
    EXPECT_EQ(gc->object_count, 0u);
    EXPECT_EQ(gc->ephemeron_count, 0);
}

TEST_F(GCHeapTest, EphemeronReachabilityConvergesTransitively) {
    ephemeron_clear_calls = 0;
    uint64_t first_key = string_item(make_string("first-key"));
    uint64_t second_key = string_item(make_string("second-key"));
    uint64_t final_value = string_item(make_string("final-value"));
    uint64_t root = first_key;
    gc_register_root(gc, &root);
    // Reverse registration proves that a newly marked key triggers another pass.
    ASSERT_TRUE(gc_register_ephemeron(gc, &second_key, &final_value,
        test_ephemeron_clear, &ephemeron_clear_calls));
    ASSERT_TRUE(gc_register_ephemeron(gc, &first_key, &second_key,
        test_ephemeron_clear, &ephemeron_clear_calls));

    gc_collect(gc, NULL, 0);

    EXPECT_NE(second_key, 0u);
    EXPECT_NE(final_value, 0u);
    EXPECT_EQ(ephemeron_clear_calls, 0);
    EXPECT_EQ(gc->object_count, 3u);
    EXPECT_EQ(gc->ephemeron_count, 0);
    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, EphemeronValueCannotKeepItsOwnKeyAlive) {
    ephemeron_clear_calls = 0;
    void* key_object = make_list(0, 1);
    void* value_object = make_list(1, 1);
    uint64_t key = list_item(key_object);
    uint64_t value = list_item(value_object);
    uint64_t* value_items = *(uint64_t**)((uint8_t*)value_object +
        LAMBDA_GC_OFF_LIST_ITEMS);
    ASSERT_NE(value_items, nullptr);
    value_items[0] = key;
    ASSERT_TRUE(gc_register_ephemeron(gc, &key, &value,
        test_ephemeron_clear, &ephemeron_clear_calls));

    gc_collect(gc, NULL, 0);

    // A WeakMap value-to-key cycle has no independent root and must not turn
    // the ephemeron into the strong edge that caused retained editor state.
    EXPECT_EQ(key, 0u);
    EXPECT_EQ(value, 0u);
    EXPECT_EQ(ephemeron_clear_calls, 1);
    EXPECT_EQ(gc->object_count, 0u);
}

TEST_F(GCHeapTest, EphemeronRegistryGrowsAndClearsManyDeadEntries) {
    static const int entry_count = 128;
    uint64_t keys[entry_count] = {};
    uint64_t values[entry_count] = {};
    ephemeron_clear_calls = 0;

    for (int i = 0; i < entry_count; i++) {
        keys[i] = string_item(make_string("dead-key"));
        values[i] = string_item(make_string("dead-value"));
        ASSERT_TRUE(gc_register_ephemeron(gc, &keys[i], &values[i],
            test_ephemeron_clear, &ephemeron_clear_calls));
    }
    ASSERT_GE(gc->ephemeron_capacity, entry_count);

    gc_collect(gc, NULL, 0);

    EXPECT_EQ(ephemeron_clear_calls, entry_count);
    EXPECT_EQ(gc->ephemeron_count, 0);
    EXPECT_EQ(gc->object_count, 0u);
    for (int i = 0; i < entry_count; i++) {
        EXPECT_EQ(keys[i], 0u);
        EXPECT_EQ(values[i], 0u);
    }
}

TEST_F(GCHeapTest, EphemeronRegistryDoesNotRootAcrossCollections) {
    ephemeron_clear_calls = 0;
    uint64_t key = string_item(make_string("one-cycle-key"));
    uint64_t value = string_item(make_string("one-cycle-value"));
    uint64_t root = key;
    gc_register_root(gc, &root);
    ASSERT_TRUE(gc_register_ephemeron(gc, &key, &value,
        test_ephemeron_clear, &ephemeron_clear_calls));

    gc_collect(gc, NULL, 0);
    ASSERT_EQ(gc->object_count, 2u);
    ASSERT_EQ(gc->ephemeron_count, 0);

    gc_unregister_root(gc, &root);
    gc_collect(gc, NULL, 0);

    // Registrations describe one mark graph only; retaining them would keep
    // otherwise dead WeakMap keys and values alive on every later collection.
    EXPECT_EQ(gc->object_count, 0u);
    EXPECT_EQ(gc->ephemeron_count, 0);
}

TEST_F(GCHeapTest, RegisterRoot) {
    uint64_t slot1 = 0;
    uint64_t slot2 = 0;

    gc_register_root(gc, &slot1);
    EXPECT_EQ(gc->root_slot_count, 1);

    gc_register_root(gc, &slot2);
    EXPECT_EQ(gc->root_slot_count, 2);

    // duplicate registration should be idempotent
    gc_register_root(gc, &slot1);
    EXPECT_EQ(gc->root_slot_count, 2);
}

TEST_F(GCHeapTest, TryRegisterRootReportsCanonicalRegistration) {
    uint64_t slot = 0;
    EXPECT_EQ(gc_try_register_root(gc, &slot), 1);
    EXPECT_EQ(gc_try_register_root(gc, &slot), 1);
    EXPECT_EQ(gc->root_slot_count, 1);
    EXPECT_EQ(gc_try_register_root(nullptr, &slot), 0);
}

TEST_F(GCHeapTest, ObjectRootsBalanceNestedAndOutOfOrderOwners) {
    void* first = make_string("first");
    void* middle = make_string("middle");
    void* last = make_string("last");
    ASSERT_TRUE(gc_try_register_object_root(gc, first));
    ASSERT_TRUE(gc_try_register_object_root(gc, middle));
    ASSERT_TRUE(gc_try_register_object_root(gc, last));
    ASSERT_TRUE(gc_try_register_object_root(gc, first));
    EXPECT_EQ(gc->object_root_count, 3);

    gc_unregister_object_root(gc, middle);
    gc_unregister_object_root(gc, first);
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->object_count, 2u);
    EXPECT_TRUE(gc_is_managed(gc, first));
    EXPECT_TRUE(gc_is_managed(gc, last));

    gc_unregister_object_root(gc, first);
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->object_count, 1u);
    EXPECT_TRUE(gc_is_managed(gc, last));
    gc_unregister_object_root(gc, last);
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->object_count, 0u);
    EXPECT_EQ(gc->object_root_count, 0);
}

TEST_F(GCHeapTest, RootRangeUpdatesAndOutOfOrderRemovalPreserveLiveness) {
    uint64_t first[] = {string_item(make_string("first")), string_item(make_string("removed"))};
    uint64_t last[] = {string_item(make_string("last"))};
    gc_register_root_range(gc, first, 2);
    gc_register_root_range(gc, last, 1);
    gc_register_root_range(gc, first, 1);
    EXPECT_EQ(gc->root_range_count, 2);
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->object_count, 2u);

    gc_unregister_root_range(gc, first);
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->object_count, 1u);
    gc_unregister_root_range(gc, last);
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->object_count, 0u);
    EXPECT_EQ(gc->root_range_count, 0);
}

#ifndef NDEBUG
TEST_F(GCHeapTest, NoGcScopeRejectsPublicAllocation) {
    EXPECT_DEATH({
        gc_no_gc_scope_begin(gc);
        (void)gc_heap_alloc(gc, 16, LMD_TYPE_STRING);
    }, ".*");
}

TEST_F(GCHeapTest, NoGcScopeSupportsBalancedNesting) {
    gc_no_gc_scope_begin(gc);
    gc_no_gc_scope_begin(gc);
    gc_no_gc_scope_end(gc);
    gc_no_gc_scope_end(gc);
    EXPECT_EQ(gc->no_gc_scope_depth, 0);
}
#endif

TEST_F(GCHeapTest, ScopeCheckpointRestoresAbandonedScopes) {
    gc_scope_checkpoint_t checkpoint = gc_scope_checkpoint_capture(gc);
    gc_defer_collection_begin(gc);
    gc_defer_collection_begin(gc);
#ifndef NDEBUG
    gc_no_gc_scope_begin(gc);
    gc_no_gc_scope_begin(gc);
#endif

    EXPECT_TRUE(gc_scope_checkpoint_restore(gc, &checkpoint));
    EXPECT_EQ(gc->defer_collection_depth, 0);
#ifndef NDEBUG
    EXPECT_EQ(gc->no_gc_scope_depth, 0);
#endif
    EXPECT_NE(gc_heap_alloc(gc, 16, LMD_TYPE_STRING), nullptr);
}

TEST_F(GCHeapTest, UnregisterRoot) {
    uint64_t slot1 = 0, slot2 = 0, slot3 = 0;
    gc_register_root(gc, &slot1);
    gc_register_root(gc, &slot2);
    gc_register_root(gc, &slot3);
    EXPECT_EQ(gc->root_slot_count, 3);

    gc_unregister_root(gc, &slot2);
    EXPECT_EQ(gc->root_slot_count, 2);

    // verify remaining slots are slot1 and slot3
    EXPECT_EQ(gc->root_slots[0], &slot1);
    EXPECT_EQ(gc->root_slots[1], &slot3);
}

// ============================================================================
// 4. Mark Phase
// ============================================================================

TEST_F(GCHeapTest, MarkSingleObject) {
    void* str = make_string("hello");
    gc_header_t* header = gc_get_header(str);

    // object should start unmarked
    EXPECT_EQ(header->mark_epoch, 0);

    // mark it via tagged Item
    gc->mark_top = 0;
    gc_mark_item(gc, string_item(str));

    // should be marked and on the mark stack
    EXPECT_EQ(header->mark_epoch, gc->mark_epoch);
    EXPECT_GE(gc->mark_top, 1);
}

TEST_F(GCHeapTest, WrappingMarkEpochPreservesRootedObjects) {
    uint64_t root = string_item(make_string("root across wraparound"));
    gc_register_root(gc, &root);
    for (int i = 0; i < UINT8_MAX + 1; i++) {
        gc_collect(gc, nullptr, 0);
        ASSERT_EQ(gc->object_count, 1u);
    }
    gc_unregister_root(gc, &root);
    gc_collect(gc, nullptr, 0);
    EXPECT_EQ(gc->object_count, 0u);
}

TEST_F(GCHeapTest, MarkInlineValueIgnored) {
    // inline int values should not cause any marking
    gc->mark_top = 0;
    gc_mark_item(gc, int_item(42));
    EXPECT_EQ(gc->mark_top, 0);

    // null item
    gc_mark_item(gc, 0);
    EXPECT_EQ(gc->mark_top, 0);
}

TEST_F(GCHeapTest, ScalarObjectTagsAreRejectedBeforePublication) {
    const uint16_t scalar_tags[] = {
        LMD_TYPE_INT64, LMD_TYPE_UINT64, LMD_TYPE_FLOAT,
    };
    for (size_t i = 0; i < sizeof(scalar_tags) / sizeof(scalar_tags[0]); i++) {
        // Wide scalars require caller/container-owned homes; admitting any tag
        // here would make the marker treat an ownerless GC cell as a leaf.
        EXPECT_DEATH({
            (void)gc_heap_alloc(gc, sizeof(uint64_t), scalar_tags[i]);
        }, "gc-scalar-invariant");
    }
    EXPECT_EQ(gc->object_count, 0u);
}

TEST_F(GCHeapTest, MarkListTracesChildren) {
    // create a list with two string children
    void* str_a = make_string("alpha");
    void* str_b = make_string("beta");
    void* list = make_list(2, 4);

    // set items
    uint8_t* p = (uint8_t*)list;
    uint64_t* items = (uint64_t*)(*(void**)(p + LAMBDA_GC_OFF_LIST_ITEMS));
    items[0] = string_item(str_a);
    items[1] = string_item(str_b);

    // use gc_collect to test full mark/trace cycle
    // root the list — children should be kept alive through tracing
    uint64_t root = list_item(list);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    // list + 2 strings should survive (dead_str not in this test = all 3 survive)
    // We had 3 objects total (str_a, str_b, list), all reachable
    EXPECT_EQ(gc->object_count, 3u);

    // A completed trace does not mark anything in the next cycle.
    EXPECT_NE(gc_get_header(list)->mark_epoch, gc->mark_epoch);

    gc_unregister_root(gc, &root);
}

// ============================================================================
// 5. Full Collection — Live Objects Survive, Dead Objects Freed
// ============================================================================

TEST_F(GCHeapTest, CollectFreesUnreachableObjects) {
    // create some objects
    void* alive_str = make_string("keep me");
    void* dead_str1 = make_string("garbage 1");
    void* dead_str2 = make_string("garbage 2");

    size_t initial_count = gc->object_count;
    EXPECT_EQ(initial_count, 3u);

    // register alive_str as a root
    uint64_t root = string_item(alive_str);
    gc_register_root(gc, &root);

    // registered root keeps the object alive across collection
    gc_collect(gc, NULL, 0);

    // alive_str should survive, dead objects should be freed
    EXPECT_EQ(gc->object_count, 1u);
    EXPECT_EQ(gc->collections, 1u);
    EXPECT_GT(gc->bytes_collected, 0u);

    // verify the surviving object
    gc_header_t* h = gc->all_objects;
    ASSERT_NE(h, nullptr);
    EXPECT_EQ((void*)(h + 1), alive_str);

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, CollectPreservesAllRooted) {
    void* s1 = make_string("one");
    void* s2 = make_string("two");
    void* s3 = make_string("three");

    uint64_t roots[3] = { string_item(s1), string_item(s2), string_item(s3) };

    gc_collect(gc, roots, 3);

    // all three should survive
    EXPECT_EQ(gc->object_count, 3u);
}

TEST_F(GCHeapTest, CollectEmptyHeap) {
    // should not crash on empty heap
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->collections, 1u);
    EXPECT_EQ(gc->object_count, 0u);
}

// ============================================================================
// 6. Data Compaction
// ============================================================================

TEST_F(GCHeapTest, CompactMovesNurseryData) {
    // create a list with data in nursery
    void* list = make_list(2, 4);
    uint8_t* p = (uint8_t*)list;
    void* old_items = *(void**)(p + LAMBDA_GC_OFF_LIST_ITEMS);

    // items should be in nursery
    EXPECT_TRUE(gc_is_nursery_data(gc, old_items));

    // root the list and collect (compaction should move items to tenured)
    uint64_t root = list_item(list);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    // items should now be in tenured, NOT nursery
    void* new_items = *(void**)(p + LAMBDA_GC_OFF_LIST_ITEMS);
    EXPECT_FALSE(gc_is_nursery_data(gc, new_items));
    // items pointer should have changed (moved from nursery to tenured)
    EXPECT_NE(old_items, new_items);

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, CompactPreservesListData) {
    // create a list with known Item values
    void* list = make_list(3, 4);
    uint8_t* p = (uint8_t*)list;
    uint64_t* items = (uint64_t*)(*(void**)(p + LAMBDA_GC_OFF_LIST_ITEMS));
    items[0] = int_item(10);
    items[1] = int_item(20);
    items[2] = int_item(30);

    uint64_t root = list_item(list);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    // verify items data was preserved after compaction
    uint64_t* new_items = (uint64_t*)(*(void**)(p + LAMBDA_GC_OFF_LIST_ITEMS));
    EXPECT_EQ(new_items[0], int_item(10));
    EXPECT_EQ(new_items[1], int_item(20));
    EXPECT_EQ(new_items[2], int_item(30));

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, CompactionSurvivesScratchAllocationFailureWithoutRetainingOwners) {
    uint64_t root = ItemNull.item;
    gc_register_root(gc, &root);
    const size_t counts[] = {1, (size_t)gc->mark_capacity + 1};
    for (size_t count : counts) {
        // a chain keeps the mark stack shallow while its owner worklist grows.
        for (size_t index = 0; index < count; index++) {
            uint8_t* node = (uint8_t*)make_list(2, 2);
            uint64_t* items = *(uint64_t**)(node + LAMBDA_GC_OFF_LIST_ITEMS);
            items[0] = root;
            items[1] = int_item((int64_t)index);
            root = list_item(node);
        }
        memtrack_fault_inject(0);
        gc_collect(gc, NULL, 0);
        memtrack_fault_clear();
        // cover both a failed first allocation and growth after a prior cycle.
        // the following successful cycle must not reuse stale owner entries.
        for (int cycle = 0; cycle < 2; cycle++) {
            uint64_t node = root;
            for (size_t remaining = count; remaining > 0; remaining--) {
                uint64_t* items = *(uint64_t**)((uint8_t*)(uintptr_t)node + LAMBDA_GC_OFF_LIST_ITEMS);
                EXPECT_EQ(items[1], int_item((int64_t)remaining - 1));
                node = items[0];
            }
            EXPECT_EQ(node, ItemNull.item);
            gc_collect(gc, NULL, 0);
        }
        root = ItemNull.item;
        gc_collect(gc, NULL, 0);
        EXPECT_EQ(gc->object_count, 0u);
    }
    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, ReachableWorklistGrowsAndCompactsEveryLiveBuffer) {
    const int children = gc->mark_capacity + 1;
    void* parent = make_list(children, children);
    uint64_t* items = list_items(parent);
    for (int i = 0; i < children; i++) {
        void* child = make_list(1, 1);
        list_items(child)[0] = int_item(i);
        items[i] = list_item(child);
        make_string("dead-interleaved-header");
    }
    uint64_t root = list_item(parent);
    gc_collect(gc, &root, 1);
    EXPECT_EQ(gc->object_count, (size_t)children + 1);
    EXPECT_GT(gc->mark_capacity, children);
    EXPECT_EQ(gc->mark_top, 0);
    EXPECT_FALSE(gc_is_nursery_data(gc, ((LambdaGcListLayout*)parent)->items));
    items = list_items(parent);
    for (int i = 0; i < children; i++) {
        void* child = (void*)(uintptr_t)(items[i] & UINT64_C(0x00FFFFFFFFFFFFFF));
        uint64_t* values = list_items(child);
        EXPECT_FALSE(gc_is_nursery_data(gc, values));
        EXPECT_EQ(values[0], int_item(i));
    }
}

TEST_F(GCHeapTest, MarkWorklistGrowthFailureAbandonsCollectionWithoutMutation) {
    void* parent = make_list(2, 2);
    void* child = make_list(1, 1);
    list_items(parent)[0] = list_item(child);
    list_items(parent)[1] = list_item(make_list(1, 1));
    list_items(child)[0] = int_item(42);
    uint64_t root = list_item(parent);
    uint64_t weak = string_item(make_string("unreachable-but-not-yet-swept"));
    gc_register_weak(gc, &weak, nullptr, nullptr);
    gc_header_t** stack = gc->mark_stack;
    gc->mark_capacity = 1;
    size_t nursery_before = gc_data_zone_used(gc->data_zone);

    memtrack_fault_inject(0);
    gc_collect(gc, &root, 1);
    memtrack_fault_clear();
    EXPECT_EQ(gc->mark_stack, stack);
    EXPECT_EQ(gc->mark_capacity, 1);
    EXPECT_EQ(gc->mark_top, 0);
    EXPECT_EQ(gc->collecting, 0);
    EXPECT_EQ(gc->collections, 0u);
    EXPECT_EQ(gc->object_count, 4u);
    EXPECT_NE(weak, 0u);
    EXPECT_EQ(gc_data_zone_used(gc->data_zone), nursery_before);
    EXPECT_TRUE(gc_is_nursery_data(gc, ((LambdaGcListLayout*)parent)->items));
    EXPECT_TRUE(gc_is_nursery_data(gc, ((LambdaGcListLayout*)child)->items));
    EXPECT_NE(gc_get_header(parent)->mark_epoch, gc->mark_epoch);
    EXPECT_NE(gc_get_header(child)->mark_epoch, gc->mark_epoch);

    gc_collect(gc, &root, 1);
    EXPECT_EQ(gc->collections, 1u);
    EXPECT_EQ(gc->object_count, 3u);
    EXPECT_EQ(weak, 0u);
    EXPECT_EQ(list_items(child)[0], int_item(42));
    EXPECT_FALSE(gc_is_nursery_data(gc, ((LambdaGcListLayout*)child)->items));
    gc_unregister_weak(gc, &weak);
}

TEST_F(GCHeapTest, EphemeronWorklistFailureDoesNotClearUnprocessedEntries) {
    uint64_t key = string_item(make_string("live-key"));
    void* live_value = make_list(2, 2);
    // Strings mark in place. Two traceable children are needed to grow the worklist.
    for (int i = 0; i < 2; i++) {
        void* child = make_list(1, 1);
        list_items(child)[0] = string_item(make_string("live-child"));
        list_items(live_value)[i] = list_item(child);
    }
    uint64_t value = list_item(live_value);
    uint64_t dead_key = string_item(make_string("dead-key"));
    uint64_t dead_value = string_item(make_string("dead-value"));
    ASSERT_TRUE(gc_register_ephemeron(gc, &dead_key, &dead_value, nullptr, nullptr));
    ASSERT_TRUE(gc_register_ephemeron(gc, &key, &value, nullptr, nullptr));
    gc_set_root_visitor(gc, [](gc_heap_t* heap) {
        const gc_ephemeron_t pending = heap->ephemerons[0];
        EXPECT_TRUE(gc_register_ephemeron(heap, pending.key_slot, pending.value_slot, nullptr, nullptr));
    });
    gc->mark_capacity = 1;
    memtrack_fault_inject(0);
    gc_collect(gc, &key, 1);
    memtrack_fault_clear();
    gc_set_root_visitor(gc, nullptr);
    EXPECT_EQ(gc->collections, 0u);
    EXPECT_EQ(gc->object_count, 8u);
    EXPECT_NE(dead_key, 0u);
    EXPECT_NE(dead_value, 0u);
    EXPECT_NE(value, 0u);
    EXPECT_EQ(gc->ephemeron_count, 2);

    gc_collect(gc, &key, 1);
    EXPECT_EQ(gc->collections, 1u);
    EXPECT_EQ(gc->object_count, 6u);
    EXPECT_EQ(dead_key, 0u);
    EXPECT_EQ(dead_value, 0u);
    void* list = (void*)(uintptr_t)(value & UINT64_C(0x00FFFFFFFFFFFFFF));
    EXPECT_FALSE(gc_is_nursery_data(gc, list_items(list)));
    EXPECT_EQ(gc->ephemeron_count, 0);
}

TEST_F(GCHeapTest, CompactPromotesArrayNumBaseAndRebindsLiveView) {
    // Build the checked ArrayNum ABI used by the C collector: the view is newer
    // and therefore visited before its base in the all_objects list.
    uint8_t* base = (uint8_t*)gc_heap_calloc(gc, sizeof(LambdaGcListLayout),
        LMD_TYPE_ARRAY_NUM);
    ASSERT_NE(base, nullptr);
    base[LAMBDA_GC_OFF_CONTAINER_TYPE_ID] = LMD_TYPE_ARRAY_NUM;
    base[LAMBDA_GC_OFF_CONTAINER_MAP_KIND] = ELEM_INT64;
    int64_t* base_data = (int64_t*)gc_data_alloc(gc, 4 * sizeof(int64_t));
    ASSERT_NE(base_data, nullptr);
    base_data[0] = 10;
    base_data[1] = 20;
    base_data[2] = 30;
    base_data[3] = 40;
    *(void**)(base + LAMBDA_GC_OFF_LIST_ITEMS) = base_data;
    *(int64_t*)(base + LAMBDA_GC_OFF_LIST_LENGTH) = 4;
    *(int64_t*)(base + LAMBDA_GC_OFF_LIST_CAPACITY) = 4;

    uint8_t* view = (uint8_t*)gc_heap_calloc(gc, sizeof(LambdaGcListLayout),
        LMD_TYPE_ARRAY_NUM);
    ASSERT_NE(view, nullptr);
    view[LAMBDA_GC_OFF_CONTAINER_TYPE_ID] = LMD_TYPE_ARRAY_NUM;
    view[LAMBDA_GC_OFF_CONTAINER_ARRAY_FLAGS] = 0x03;  // is_ndim | is_view
    view[LAMBDA_GC_OFF_CONTAINER_MAP_KIND] = ELEM_INT64;
    size_t shape_bytes = sizeof(ArrayNumShape) + 2 * sizeof(int64_t);
    ArrayNumShape* shape = (ArrayNumShape*)gc_data_alloc(gc, shape_bytes);
    ASSERT_NE(shape, nullptr);
    memset(shape, 0, shape_bytes);
    shape->ndim = 1;
    shape->is_c_contig = 1;
    shape->is_f_contig = 1;
    shape->backing_kind = ARRAY_NUM_BACKING_GC_VIEW;
    shape->offset = 1;
    shape->base = base;
    array_num_shape_dims(shape)[0] = 2;
    array_num_shape_strides(shape)[0] = 1;
    *(void**)(view + LAMBDA_GC_OFF_LIST_ITEMS) = base_data + 1;
    *(int64_t*)(view + LAMBDA_GC_OFF_LIST_LENGTH) = 2;
    *(void**)(view + LAMBDA_GC_OFF_LIST_EXTRA) = shape;
    *(int64_t*)(view + LAMBDA_GC_OFF_LIST_CAPACITY) = 2;

    uint64_t root = list_item(view);
    gc_register_root(gc, &root);
    gc_collect(gc, NULL, 0);

    int64_t* promoted_base = *(int64_t**)(base + LAMBDA_GC_OFF_LIST_ITEMS);
    int64_t* rebound_view = *(int64_t**)(view + LAMBDA_GC_OFF_LIST_ITEMS);
    EXPECT_FALSE(gc_is_nursery_data(gc, promoted_base));
    EXPECT_NE(promoted_base, base_data);
    EXPECT_EQ(rebound_view, promoted_base + 1);
    EXPECT_EQ(rebound_view[0], 20);
    EXPECT_EQ(rebound_view[1], 30);

    // Nursery reuse must not overwrite the promoted owner or its rebound alias.
    int64_t* reused = (int64_t*)gc_data_alloc(gc, 4 * sizeof(int64_t));
    ASSERT_NE(reused, nullptr);
    for (int i = 0; i < 4; i++) reused[i] = 99;
    EXPECT_EQ(rebound_view[0], 20);
    EXPECT_EQ(rebound_view[1], 30);

    gc_unregister_root(gc, &root);
}

// ============================================================================
// 7. Reachability Through Object Graph
// ============================================================================

TEST_F(GCHeapTest, CollectTracesListChildren) {
    // create a list that references strings
    void* str_a = make_string("alpha");
    void* str_b = make_string("beta");
    void* dead_str = make_string("dead");
    void* list = make_list(2, 4);

    uint8_t* p = (uint8_t*)list;
    uint64_t* items = (uint64_t*)(*(void**)(p + LAMBDA_GC_OFF_LIST_ITEMS));
    items[0] = string_item(str_a);
    items[1] = string_item(str_b);

    // root only the list — strings should be kept alive through tracing
    uint64_t root = list_item(list);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    // list + 2 strings survive, dead_str is collected
    EXPECT_EQ(gc->object_count, 3u);

    gc_unregister_root(gc, &root);
}

// ============================================================================
// 8. Multiple Collection Cycles
// ============================================================================

TEST_F(GCHeapTest, MultipleCollections) {
    uint64_t root = 0;
    gc_register_root(gc, &root);

    // cycle 1: allocate and release
    void* str1 = make_string("cycle1");
    root = string_item(str1);
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->object_count, 1u);
    EXPECT_EQ(gc->collections, 1u);

    // cycle 2: allocate more, release old
    void* str2 = make_string("cycle2");
    root = string_item(str2);
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->object_count, 1u);
    EXPECT_EQ(gc->collections, 2u);

    // cycle 3: no allocations
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc->object_count, 1u);
    EXPECT_EQ(gc->collections, 3u);

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, RepeatedSharedRootsAreRevalidatedForEveryCollection) {
    void* object = make_string("shared root");
    uint64_t roots[257];
    for (auto& root : roots) root = string_item(object);
    for (unsigned cycle = 0; cycle < 3; cycle++) {
        gc_collect_with_root_region(gc, NULL, 0, roots, 257);
        EXPECT_EQ(gc->object_count, 1u);
        EXPECT_EQ(((String*)object)->len, 11u);
    }
    for (auto& root : roots) root = 0;
    gc_collect_with_root_region(gc, NULL, 0, roots, 257);
    EXPECT_EQ(gc->object_count, 0u);
}

// ============================================================================
// 9. Collection Trigger (Threshold-Based)
// ============================================================================

static int trigger_count = 0;
static void test_collect_callback(void) {
    trigger_count++;
}

TEST_F(GCHeapTest, ShouldCollectThreshold) {
    // initially, data zone is empty — should NOT trigger
    EXPECT_FALSE(gc_should_collect(gc));

    // set a very low threshold for testing
    gc->gc_threshold = 128;

    // allocate enough data to exceed threshold
    gc_data_alloc(gc, 64);
    gc_data_alloc(gc, 64);
    EXPECT_TRUE(gc_should_collect(gc));
}

TEST_F(GCHeapTest, AutoTriggerCallback) {
    trigger_count = 0;

    // set a low threshold and a callback
    gc->gc_threshold = 64;
    gc_set_collect_callback(gc, test_collect_callback);

    // first alloc under threshold — no trigger
    gc_data_alloc(gc, 32);
    EXPECT_EQ(trigger_count, 0);

    // fill to just past threshold
    gc_data_alloc(gc, 48);
    // now at 80 bytes used, exceeding 64 threshold — next alloc triggers
    EXPECT_EQ(trigger_count, 0);  // trigger fires BEFORE alloc, so check on next alloc

    // this alloc causes the threshold check → triggers callback
    gc_data_alloc(gc, 16);
    EXPECT_GE(trigger_count, 1);
}

TEST_F(GCHeapTest, ExternalPayloadPressureTracksPhysicalLifetime) {
    trigger_count = 0;
    gc_set_collect_callback(gc, test_collect_callback);

    gc_external_record_alloc(gc, 128, GC_EXTERNAL_KIND_ARRAYBUFFER);
    gc_external_stats_t allocated = gc_heap_get_external_stats(gc);
    EXPECT_EQ(allocated.live_bytes, 128u);
    EXPECT_EQ(allocated.live_by_kind[GC_EXTERNAL_KIND_ARRAYBUFFER], 128u);
    EXPECT_EQ(allocated.allocation_count, 1u);

    gc_external_preflight(gc, GC_EXTERNAL_PRESSURE_THRESHOLD - 128,
        GC_EXTERNAL_KIND_ARRAYBUFFER);
    EXPECT_EQ(trigger_count, 1);
    gc_external_stats_t pressured = gc_heap_get_external_stats(gc);
    EXPECT_EQ(pressured.pressure_collections, 1u);

    gc_collect(gc, NULL, 0);
    gc_external_stats_t collected = gc_heap_get_external_stats(gc);
    EXPECT_EQ(collected.bytes_since_collection, 0u);

    gc_external_record_release(gc, 128, GC_EXTERNAL_KIND_ARRAYBUFFER);
    gc_external_stats_t released = gc_heap_get_external_stats(gc);
    EXPECT_EQ(released.live_bytes, 0u);
    EXPECT_EQ(released.live_by_kind[GC_EXTERNAL_KIND_ARRAYBUFFER], 0u);
    EXPECT_EQ(released.release_count, 1u);
}

TEST_F(GCHeapTest, FullTenuredCompactionReleasesDeadPromotedBuffers) {
    const int64_t capacity = (int64_t)(GC_TENURED_FULL_COMPACT_THRESHOLD /
        (2 * sizeof(uint64_t)));
    ASSERT_GT(capacity, 0);
    uint64_t root = 0;
    gc_register_root(gc, &root);

    void* first = make_list(1, capacity);
    root = list_item(first);
    gc_collect(gc, NULL, 0);
    EXPECT_EQ(gc_data_zone_used(gc->tenured_data),
        (size_t)capacity * sizeof(uint64_t));

    void* second = make_list(1, capacity);
    root = list_item(second);
    gc_collect(gc, NULL, 0);

    void* third = make_list(1, capacity);
    root = list_item(third);
    gc_collect(gc, NULL, 0);

    gc_tune_stats_t stats = gc_heap_get_tune_stats(gc);
    EXPECT_EQ(stats.full_data_compactions, 1u);
    EXPECT_GE(stats.full_data_bytes_released,
        (size_t)GC_TENURED_FULL_COMPACT_THRESHOLD);
    EXPECT_LT(gc_data_zone_used(gc->tenured_data),
        (size_t)GC_TENURED_FULL_COMPACT_THRESHOLD);
    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, ForcedScheduleCoversEveryPublicAllocationPath) {
    trigger_count = 0;
    gc_set_collect_callback(gc, test_collect_callback);
    gc_set_force_collect_interval(gc, 1);

    int cls = gc_object_zone_class_index(32);
    ASSERT_GE(cls, 0);
    size_t slot_size = sizeof(gc_header_t) + gc_object_zone_class_size(cls);

    ASSERT_NE(gc_heap_alloc(gc, 32, LMD_TYPE_STRING), nullptr);
    ASSERT_NE(gc_heap_calloc(gc, 32, LMD_TYPE_STRING), nullptr);
    ASSERT_NE(gc_heap_calloc_class(gc, 32, LMD_TYPE_STRING, cls), nullptr);
    ASSERT_NE(gc_heap_bump_alloc(gc, slot_size, 32, LMD_TYPE_STRING, cls), nullptr);
    ASSERT_NE(gc_data_alloc(gc, 32), nullptr);

    EXPECT_EQ(trigger_count, 5);
    EXPECT_EQ(gc_get_forced_collection_count(gc), 5u);

    // A collection may allocate internal data while the guard is active; that
    // work must not recursively trigger another forced collection.
    gc->collecting = 1;
    ASSERT_NE(gc_data_alloc(gc, 32), nullptr);
    gc->collecting = 0;
    EXPECT_EQ(trigger_count, 5);
    EXPECT_EQ(gc_get_forced_collection_count(gc), 5u);
}

TEST_F(GCHeapTest, RandomForcedScheduleIsSeedReproducible) {
    trigger_count = 0;
    gc_set_collect_callback(gc, test_collect_callback);
    gc_set_force_collect_random(gc, 0x12345678u, 4);

    for (int i = 0; i < 32; i++) {
        ASSERT_NE(gc_heap_alloc(gc, 16, LMD_TYPE_STRING), nullptr);
    }
    int first_count = trigger_count;
    ASSERT_GT(first_count, 0);
    ASSERT_LT(first_count, 32);

    trigger_count = 0;
    gc_set_force_collect_random(gc, 0x12345678u, 4);
    for (int i = 0; i < 32; i++) {
        ASSERT_NE(gc_heap_alloc(gc, 16, LMD_TYPE_STRING), nullptr);
    }
    EXPECT_EQ(trigger_count, first_count);
    EXPECT_EQ(gc_get_forced_collection_count(gc), (size_t)first_count);
}

TEST_F(GCHeapTest, ReentrancyGuard) {
    // during collection, gc_data_alloc should NOT re-trigger
    gc->gc_threshold = 64;
    gc->collecting = 1;  // simulate active collection
    gc_set_collect_callback(gc, test_collect_callback);

    trigger_count = 0;
    gc_data_alloc(gc, 128);  // over threshold, but collecting flag blocks
    EXPECT_EQ(trigger_count, 0);

    gc->collecting = 0;
}

// ============================================================================
// 10. Explicit Free (gc_heap_pool_free)
// ============================================================================

TEST_F(GCHeapTest, ExplicitFreeReducesCount) {
    void* ptr = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    EXPECT_EQ(gc->object_count, 1u);

    gc_heap_pool_free(gc, ptr);
    EXPECT_EQ(gc->object_count, 0u);

    // double-free should be safe
    gc_heap_pool_free(gc, ptr);
    EXPECT_EQ(gc->object_count, 0u);
}

TEST_F(GCHeapTest, FreedObjectsCleanedInSweep) {
    void* a = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    void* b = gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    gc_heap_pool_free(gc, a);

    // root b so it survives
    uint64_t root = string_item(b);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    // only b should remain
    EXPECT_EQ(gc->object_count, 1u);

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, PoisonFreedOverwritesDeadPayloadAndRecycledSlotIsZeroed) {
    gc_set_poison_freed(gc, 1);
    EXPECT_EQ(gc_get_poison_freed(gc), 1);

    uint8_t* dead = (uint8_t*)gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    ASSERT_NE(dead, nullptr);
    memset(dead, 0x5A, 32);

    gc_collect(gc, NULL, 0);

    for (int i = 0; i < 32; i++) {
        EXPECT_EQ(dead[i], GC_FREED_POISON_BYTE);
    }

    uint8_t* recycled = (uint8_t*)gc_heap_alloc(gc, 32, LMD_TYPE_STRING);
    ASSERT_EQ(recycled, dead);
    for (int i = 0; i < 32; i++) {
        EXPECT_EQ(recycled[i], 0);
    }
}

TEST_F(GCHeapTest, PoisonFreedCoversExplicitFreeBeforeSweep) {
    gc_set_poison_freed(gc, 1);
    uint8_t* dead = (uint8_t*)gc_heap_alloc(gc, 24, LMD_TYPE_STRING);
    ASSERT_NE(dead, nullptr);
    memset(dead, 0x5A, 24);

    gc_heap_pool_free(gc, dead);

    for (int i = 0; i < 24; i++) {
        EXPECT_EQ(dead[i], GC_FREED_POISON_BYTE);
    }
    gc_collect(gc, NULL, 0);
}

// ============================================================================
// 11. Collection Statistics
// ============================================================================

TEST_F(GCHeapTest, CollectionStats) {
    make_string("garbage 1");
    make_string("garbage 2");
    make_string("garbage 3");

    EXPECT_EQ(gc->collections, 0u);
    EXPECT_EQ(gc->bytes_collected, 0u);

    gc_collect(gc, NULL, 0);

    EXPECT_EQ(gc->collections, 1u);
    // all 3 objects should have been collected
    EXPECT_GT(gc->bytes_collected, 0u);
    EXPECT_EQ(gc->object_count, 0u);
}

// ============================================================================
// 12. Stress Test — Many Objects
// ============================================================================

TEST_F(GCHeapTest, StressAllocCollect) {
    uint64_t root = 0;
    gc_register_root(gc, &root);

    // allocate many objects, keeping only the last one alive
    for (int i = 0; i < 1000; i++) {
        void* str = make_string("stress test string with some data");
        root = string_item(str);
    }

    EXPECT_EQ(gc->object_count, 1000u);

    gc_collect(gc, NULL, 0);

    // only the last allocated string (referenced by root) should survive
    EXPECT_EQ(gc->object_count, 1u);

    gc_unregister_root(gc, &root);
}

// ============================================================================
// 14. Closure Environment Tracing
// ============================================================================

// Helper: create a fake Function object with a closure env containing cap_count Items.
static void* make_closure(GCHeapTest* t, gc_heap_t* gc, int cap_count, uint64_t* env_items_out[]) {
    void* fn = gc_heap_calloc(gc, sizeof(LambdaGcFunctionLayout), LMD_TYPE_FUNC);
    EXPECT_NE(fn, nullptr);
    uint8_t* p = (uint8_t*)fn;
    p[LAMBDA_GC_OFF_CONTAINER_TYPE_ID] = LMD_TYPE_FUNC;
    p[LAMBDA_GC_OFF_FUNCTION_CLOSURE_FIELD_COUNT] = (uint8_t)cap_count;

    if (cap_count > 0) {
        void* env = gc_data_alloc(gc, cap_count * sizeof(uint64_t));
        EXPECT_NE(env, nullptr);
        memset(env, 0, cap_count * sizeof(uint64_t));
        *(void**)(p + LAMBDA_GC_OFF_FUNCTION_CLOSURE_ENV) = env;
        if (env_items_out) *env_items_out = (uint64_t*)env;
    }
    return fn;
}

TEST_F(GCHeapTest, ClosureEnvTracesChildren) {
    // Create a closure that captures two strings
    void* str_a = make_string("captured_a");
    void* str_b = make_string("captured_b");
    void* dead_str = make_string("not captured");

    uint64_t* env_items = nullptr;
    void* fn = make_closure(this, gc, 2, &env_items);
    ASSERT_NE(env_items, nullptr);

    // Store tagged string Items in the closure env
    env_items[0] = string_item(str_a);
    env_items[1] = string_item(str_b);

    // Root only the function — strings should survive via env tracing
    uint64_t root = list_item(fn);  // Function is a container (raw pointer)
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    // fn + 2 captured strings survive, dead_str is collected
    EXPECT_EQ(gc->object_count, 3u);

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, ClosureEnvCompactsToTenured) {
    // Create closure with env in nursery data zone
    uint64_t* env_items = nullptr;
    void* fn = make_closure(this, gc, 2, &env_items);
    ASSERT_NE(env_items, nullptr);

    // Put known values in env
    env_items[0] = int_item(42);
    env_items[1] = int_item(99);

    // Verify env is in nursery
    EXPECT_TRUE(gc_is_nursery_data(gc, env_items));

    // Root the function and collect
    uint64_t root = list_item(fn);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    // After compaction, env should be in tenured (not nursery)
    uint8_t* p = (uint8_t*)fn;
    uint64_t* new_env = (uint64_t*)(*(void**)(p + LAMBDA_GC_OFF_FUNCTION_CLOSURE_ENV));
    EXPECT_FALSE(gc_is_nursery_data(gc, new_env));
    EXPECT_NE((void*)new_env, (void*)env_items);  // pointer changed

    // Values preserved after compaction
    EXPECT_EQ(new_env[0], int_item(42));
    EXPECT_EQ(new_env[1], int_item(99));

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, ClosureCycleCollected) {
    // Build a cycle: Function -> env -> List -> [Function]
    // When neither is rooted, GC should collect the entire cycle.

    // Create a list (will hold a reference to the function)
    void* list = make_list(1, 2);

    // Create a closure that captures the list
    uint64_t* env_items = nullptr;
    void* fn = make_closure(this, gc, 1, &env_items);
    ASSERT_NE(env_items, nullptr);
    env_items[0] = list_item(list);  // fn's env -> list

    // Make the list reference the function (creating the cycle)
    uint8_t* lp = (uint8_t*)list;
    uint64_t* list_items = (uint64_t*)(*(void**)(lp + LAMBDA_GC_OFF_LIST_ITEMS));
    list_items[0] = list_item(fn);   // list -> fn

    // We have: fn -> env -> list -> fn (cycle!)
    // Total objects: fn + list + list's items data = 2 objects + 2 data allocations
    EXPECT_EQ(gc->object_count, 2u);  // fn and list

    // Collect with NO roots — the entire cycle should be freed
    gc_collect(gc, NULL, 0);

    EXPECT_EQ(gc->object_count, 0u);
}

TEST_F(GCHeapTest, ClosureCycleSurvivesWhenRooted) {
    // Same cycle as above, but root one member — all should survive
    void* list = make_list(1, 2);

    uint64_t* env_items = nullptr;
    void* fn = make_closure(this, gc, 1, &env_items);
    ASSERT_NE(env_items, nullptr);
    env_items[0] = list_item(list);

    uint8_t* lp = (uint8_t*)list;
    uint64_t* list_items = (uint64_t*)(*(void**)(lp + LAMBDA_GC_OFF_LIST_ITEMS));
    list_items[0] = list_item(fn);

    // Root the function
    uint64_t root = list_item(fn);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    // Both fn and list should survive (reachable through cycle from rooted fn)
    EXPECT_EQ(gc->object_count, 2u);

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, ClosureNoEnvSafe) {
    // Function with closure_field_count=0 and closure_env as a boxed Item (bound method pattern)
    void* fn = gc_heap_calloc(gc, sizeof(LambdaGcFunctionLayout), LMD_TYPE_FUNC);
    uint8_t* p = (uint8_t*)fn;
    p[LAMBDA_GC_OFF_CONTAINER_TYPE_ID] = LMD_TYPE_FUNC;
    p[LAMBDA_GC_OFF_FUNCTION_CLOSURE_FIELD_COUNT] = 0;
    // Set closure_env to a non-null value (boxed Item, not a real env)
    *(void**)(p + LAMBDA_GC_OFF_FUNCTION_CLOSURE_ENV) = (void*)(uintptr_t)0xDEADBEEF;

    // Root it and collect — should not crash trying to trace the fake env
    uint64_t root = list_item(fn);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    EXPECT_EQ(gc->object_count, 1u);

    gc_unregister_root(gc, &root);
}

// ============================================================================
// 10. VMap GC Tracing and Finalization
// ============================================================================

// VMap test fixtures use the same checked prefix the C collector reads.

// Test-local state for VMap callback verification
static int s_vmap_trace_calls = 0;
static void* s_vmap_trace_last_data = nullptr;
static gc_heap_t* s_vmap_trace_last_gc = nullptr;
static int s_vmap_destroy_calls = 0;
static void* s_vmap_destroy_last_obj = nullptr;
static void* s_vmap_destroy_last_data = nullptr;
// Track Items marked during trace callback
static uint64_t s_traced_items[64];
static int s_traced_item_count = 0;

static void test_vmap_trace(void* data, gc_heap_t* gc) {
    s_vmap_trace_calls++;
    s_vmap_trace_last_data = data;
    s_vmap_trace_last_gc = gc;
    // Simulate tracing: mark two Items stored at data[0] and data[1]
    // (our test fake data is an array of uint64_t Items)
    uint64_t* items = (uint64_t*)data;
    for (int i = 0; i < 2; i++) {
        if (items[i]) {
            if (s_traced_item_count < 64) {
                s_traced_items[s_traced_item_count++] = items[i];
            }
            gc_mark_item(gc, items[i]);
        }
    }
}

static void test_vmap_destroy(void* obj, void* data) {
    s_vmap_destroy_calls++;
    s_vmap_destroy_last_obj = obj;
    s_vmap_destroy_last_data = data;
    free(data);
}

static void reset_vmap_test_state() {
    s_vmap_trace_calls = 0;
    s_vmap_trace_last_data = nullptr;
    s_vmap_trace_last_gc = nullptr;
    s_vmap_destroy_calls = 0;
    s_vmap_destroy_last_obj = nullptr;
    s_vmap_destroy_last_data = nullptr;
    s_traced_item_count = 0;
    memset(s_traced_items, 0, sizeof(s_traced_items));
}

// Helper: create a fake VMap with a malloc'd data block
// The data block is an array of 2 uint64_t Items (simulating key/value pairs).
static void* make_vmap(GCHeapTest* /*t*/, gc_heap_t* gc, uint64_t item0, uint64_t item1) {
    void* obj = gc_heap_calloc(gc, sizeof(LambdaGcVMapLayout), LMD_TYPE_VMAP);
    uint8_t* p = (uint8_t*)obj;
    p[LAMBDA_GC_OFF_CONTAINER_TYPE_ID] = LMD_TYPE_VMAP;

    // Allocate fake "data" via malloc (simulates HashMapData*)
    uint64_t* fake_data = (uint64_t*)calloc(2, sizeof(uint64_t));
    fake_data[0] = item0;
    fake_data[1] = item1;

    *(void**)(p + LAMBDA_GC_OFF_VMAP_DATA) = fake_data;
    *(void**)(p + LAMBDA_GC_OFF_VMAP_VTABLE) = nullptr;
    return obj;
}

TEST_F(GCHeapTest, VMapTraceCallbackInvoked) {
    // VMap trace callback is invoked during mark phase for rooted VMaps
    reset_vmap_test_state();
    gc->vmap_trace = test_vmap_trace;
    gc->vmap_destroy = test_vmap_destroy;

    void* str = make_string("vmap_value");
    void* vm = make_vmap(this, gc, string_item(str), int_item(42));

    uint64_t root = list_item(vm);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    // trace callback should have been called once
    EXPECT_EQ(s_vmap_trace_calls, 1);
    // The string referenced by VMap should survive (marked through callback)
    EXPECT_EQ(gc->object_count, 2u);  // vm + str

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, VMapTracedValuesKeepReferencesAlive) {
    // Objects referenced only through VMap data should survive GC
    reset_vmap_test_state();
    gc->vmap_trace = test_vmap_trace;
    gc->vmap_destroy = test_vmap_destroy;

    void* str_alive = make_string("kept_alive");
    void* str_dead = make_string("unreachable");
    void* vm = make_vmap(this, gc, string_item(str_alive), int_item(99));

    EXPECT_EQ(gc->object_count, 3u);  // vm + str_alive + str_dead

    // Root only the VMap — str_alive is reachable through VMap, str_dead is not
    uint64_t root = list_item(vm);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    // str_alive survives (marked through VMap trace), str_dead is collected
    EXPECT_EQ(gc->object_count, 2u);

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, VMapDestroyCallbackOnDead) {
    // Dead VMap gets its backing data freed during sweep
    reset_vmap_test_state();
    gc->vmap_trace = test_vmap_trace;
    gc->vmap_destroy = test_vmap_destroy;

    void* vm = make_vmap(this, gc, int_item(1), int_item(2));
    EXPECT_EQ(gc->object_count, 1u);

    // Collect with no roots — VMap is dead
    gc_collect(gc, NULL, 0);

    // VMap should be collected
    EXPECT_EQ(gc->object_count, 0u);
    // destroy callback should have been called once
    EXPECT_EQ(s_vmap_destroy_calls, 1);
    EXPECT_EQ(s_vmap_destroy_last_obj, vm);
}

TEST_F(GCHeapTest, DeadFinalizerObservesSourceDataBeforeSurvivorCompaction) {
    struct Probe {
        gc_heap_t* heap;
        LambdaGcListLayout* live;
        uint64_t* source;
        bool called;
    };
    static Probe* active = nullptr;
    void* live = make_list(1, 1);
    list_items(live)[0] = int_item(42);
    Probe probe{gc, (LambdaGcListLayout*)live, list_items(live), false};
    active = &probe;
    gc->vmap_destroy = [](void* obj, void* data) {
        active->called = true;
        EXPECT_EQ(active->live->items, active->source);
        EXPECT_TRUE(gc_is_nursery_data(active->heap, active->source));
        EXPECT_EQ(active->source[0], i2it(42));
        test_vmap_destroy(obj, data);
    };
    make_vmap(this, gc, int_item(1), int_item(2));
    uint64_t root = list_item(live);
    gc_collect(gc, &root, 1);
    EXPECT_TRUE(probe.called);
    EXPECT_EQ(gc->object_count, 1u);
    EXPECT_NE(list_items(live), probe.source);
    EXPECT_EQ(list_items(live)[0], int_item(42));
    active = nullptr;
}

TEST_F(GCHeapTest, VMapDeadAlsoCollectsUnreferencedChildren) {
    // When a VMap dies, its children (strings) also die if not rooted elsewhere
    reset_vmap_test_state();
    gc->vmap_trace = test_vmap_trace;
    gc->vmap_destroy = test_vmap_destroy;

    void* str = make_string("orphan");
    void* vm = make_vmap(this, gc, string_item(str), int_item(0));
    EXPECT_EQ(gc->object_count, 2u);

    // No roots — both VMap and string are dead
    gc_collect(gc, NULL, 0);

    EXPECT_EQ(gc->object_count, 0u);
    EXPECT_EQ(s_vmap_destroy_calls, 1);
    EXPECT_EQ(s_vmap_destroy_last_obj, vm);
}

TEST_F(GCHeapTest, VMapNullDataSafe) {
    // VMap with NULL data pointer should not crash during trace or finalize
    reset_vmap_test_state();
    gc->vmap_trace = test_vmap_trace;
    gc->vmap_destroy = test_vmap_destroy;

    void* obj = gc_heap_calloc(gc, sizeof(LambdaGcVMapLayout), LMD_TYPE_VMAP);
    uint8_t* p = (uint8_t*)obj;
    p[LAMBDA_GC_OFF_CONTAINER_TYPE_ID] = LMD_TYPE_VMAP;
    *(void**)(p + LAMBDA_GC_OFF_VMAP_DATA) = nullptr;
    *(void**)(p + LAMBDA_GC_OFF_VMAP_VTABLE) = nullptr;

    // Collect with no roots — should not crash
    gc_collect(gc, NULL, 0);

    EXPECT_EQ(gc->object_count, 0u);
    // NULL backing data is not traced, but finalization still runs so host
    // VMaps can release native payloads even when the map store was lazy.
    EXPECT_EQ(s_vmap_trace_calls, 0);
    EXPECT_EQ(s_vmap_destroy_calls, 1);
    EXPECT_EQ(s_vmap_destroy_last_obj, obj);
    EXPECT_EQ(s_vmap_destroy_last_data, nullptr);
}

TEST_F(GCHeapTest, VMapNoCallbacksSafe) {
    // VMap trace/destroy with no callbacks registered should not crash
    // (gc->vmap_trace and gc->vmap_destroy stay NULL)
    EXPECT_EQ(gc->vmap_trace, nullptr);
    EXPECT_EQ(gc->vmap_destroy, nullptr);

    void* fake_data = calloc(2, sizeof(uint64_t));
    void* obj = gc_heap_calloc(gc, sizeof(LambdaGcVMapLayout), LMD_TYPE_VMAP);
    uint8_t* p = (uint8_t*)obj;
    p[LAMBDA_GC_OFF_CONTAINER_TYPE_ID] = LMD_TYPE_VMAP;
    *(void**)(p + LAMBDA_GC_OFF_VMAP_DATA) = fake_data;
    *(void**)(p + LAMBDA_GC_OFF_VMAP_VTABLE) = nullptr;

    // Root it, then collect — should silently skip tracing
    uint64_t root = list_item(obj);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    EXPECT_EQ(gc->object_count, 1u);  // survives because rooted

    // Now unroot and collect — without destroy callback, data leaks (expected)
    gc_unregister_root(gc, &root);
    gc_collect(gc, NULL, 0);

    EXPECT_EQ(gc->object_count, 0u);
    // Manually free since no callback was set
    free(fake_data);
}

// ============================================================================
// 11. Error GC Tracing and Finalization
// ============================================================================

static int s_error_trace_calls = 0;
static void* s_error_trace_last_data = nullptr;
static gc_heap_t* s_error_trace_last_gc = nullptr;
static int s_error_destroy_calls = 0;
static void* s_error_destroy_last_data = nullptr;

static uint64_t error_item(void* ptr) {
    return ((uint64_t)LMD_TYPE_ERROR << 56) |
           ((uint64_t)(uintptr_t)ptr & 0x00FFFFFFFFFFFFFFULL);
}

static void test_error_trace(void* data, gc_heap_t* gc) {
    s_error_trace_calls++;
    s_error_trace_last_data = data;
    s_error_trace_last_gc = gc;
}

static void test_error_destroy(void* data) {
    s_error_destroy_calls++;
    s_error_destroy_last_data = data;
}

static void reset_error_test_state() {
    s_error_trace_calls = 0;
    s_error_trace_last_data = nullptr;
    s_error_trace_last_gc = nullptr;
    s_error_destroy_calls = 0;
    s_error_destroy_last_data = nullptr;
}

TEST_F(GCHeapTest, ErrorTaggedPointerRootKeepsObjectAlive) {
    reset_error_test_state();
    gc->error_trace = test_error_trace;
    gc->error_destroy = test_error_destroy;

    void* error = gc_heap_calloc(gc, 32, LMD_TYPE_ERROR);
    ASSERT_NE(error, nullptr);
    uint64_t root = error_item(error);
    gc_register_root(gc, &root);

    gc_collect(gc, NULL, 0);

    EXPECT_EQ(gc->object_count, 1u);
    EXPECT_EQ(s_error_trace_calls, 1);
    EXPECT_EQ(s_error_trace_last_data, error);
    EXPECT_EQ(s_error_trace_last_gc, gc);
    EXPECT_EQ(s_error_destroy_calls, 0);

    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, ErrorDestroyCallbackOnDead) {
    reset_error_test_state();
    gc->error_trace = test_error_trace;
    gc->error_destroy = test_error_destroy;

    void* error = gc_heap_calloc(gc, 32, LMD_TYPE_ERROR);
    ASSERT_NE(error, nullptr);

    gc_collect(gc, NULL, 0);

    EXPECT_EQ(gc->object_count, 0u);
    EXPECT_EQ(s_error_trace_calls, 0);
    EXPECT_EQ(s_error_destroy_calls, 1);
    EXPECT_EQ(s_error_destroy_last_data, error);
}

TEST_F(GCHeapTest, NativeSeenSetDeduplicatesPointers) {
    gc_native_seen_t seen;
    gc_native_seen_init(&seen);

    int first = 1;
    int second = 2;
    EXPECT_EQ(gc_native_seen_seen_or_add(&seen, &first), 0);
    EXPECT_EQ(gc_native_seen_seen_or_add(&seen, &first), 1);
    EXPECT_EQ(gc_native_seen_seen_or_add(&seen, &second), 0);
    EXPECT_EQ(gc_native_seen_seen_or_add(&seen, NULL), 1);

    gc_native_seen_dispose(&seen);
}

TEST_F(GCHeapTest, CollectionReleasesEmptyRegionsAndPreservesLiveSlotAddresses) {
    gc_set_collect_callback(gc, nullptr);
    void* survivor = make_string("still live");
    uint64_t root = string_item(survivor);
    gc_register_root(gc, &root);
    for (int round = 0; round < 3; round++) {
        void* retired = nullptr;
        for (int i = 0; i < 40000; i++) {
            int cls = i % GC_NUM_SIZE_CLASSES;
            size_t size = gc_object_zone_class_size(cls);
            retired = gc_heap_bump_alloc(gc, sizeof(gc_header_t) + size,
                size, LMD_TYPE_STRING, cls);
            ASSERT_NE(retired, nullptr);
            ASSERT_NE(gc_heap_calloc_class(gc, size, LMD_TYPE_STRING, cls), nullptr);
        }
        ASSERT_TRUE(gc_is_managed(gc, retired)); // also prime the range cache that trim must invalidate
        gc_memory_stats_t before = gc_heap_get_memory_stats(gc);
        gc_collect(gc, nullptr, 0);
        EXPECT_FALSE(gc_is_managed(gc, retired));
        gc_memory_stats_t after = gc_heap_get_memory_stats(gc);
        EXPECT_LT(after.object_capacity, before.object_capacity / 2);
        EXPECT_TRUE(gc_is_managed(gc, survivor));
        EXPECT_EQ((void*)(uintptr_t)(root & UINT64_C(0x00FFFFFFFFFFFFFF)), survivor);
        EXPECT_STREQ((char*)survivor + sizeof(int32_t), "still live");
        EXPECT_LT(after.object_capacity, 5u * 1024 * 1024);
    }
    gc_unregister_root(gc, &root);
}

TEST_F(GCHeapTest, DataTrimRetainsSurvivorsAndBoundsFutureBlockSize) {
    void* survivor = make_list(1, 8);
    uint64_t root = list_item(survivor);
    gc_register_root(gc, &root);
    list_items(survivor)[0] = int_item(71);
    ASSERT_NE(gc_data_alloc(gc, 20u * 1024 * 1024), nullptr);
    gc_collect(gc, nullptr, 0);
    gc_memory_stats_t stats = gc_heap_get_memory_stats(gc);
    EXPECT_LE(stats.nursery_capacity, (size_t)GC_DATA_ZONE_BLOCK_SIZE);
    EXPECT_EQ(list_items(survivor)[0], int_item(71));
    EXPECT_LE(gc->tenured_data->block_size, (size_t)GC_DATA_ZONE_BLOCK_SIZE);
    EXPECT_GE(stats.nursery_reserved, stats.nursery_capacity);
    EXPECT_GE(stats.tenured_reserved, stats.tenured_capacity);
    gc_unregister_root(gc, &root);
}

#include "../../lambda/runtime/context_capsule.h"
#include "lambda/core/binary.h"
#include <uv.h>

class RuntimeMemoryLifetimeTest : public ::testing::Test {
protected:
    EvalContext runtime{};
    void SetUp() override {
        ASSERT_TRUE(eval_context_init(&runtime));
        heap_init();
        ASSERT_NE(runtime.heap, nullptr);
    }
    void TearDown() override {
        if (runtime.heap) heap_destroy();
        context_capsule_destroy_all(&runtime);
        EXPECT_TRUE(eval_context_shutdown(&runtime));
    }
};

TEST_F(RuntimeMemoryLifetimeTest, MapSpreadReadsRelocatedWideFields) {
    runtime.name_pool = runtime_shape_tree()->name_pool;
    int64_t signed_value = 9007199254740993LL;
    uint64_t unsigned_value = UINT64_MAX - 1;
    double cold_value = 1.0e-310;
    Item scalars[] = {{.item = l2it(&signed_value)}, {.item = u2it(&unsigned_value)},
        lambda_float_ptr_to_item(&cold_value)};
    gc_set_poison_freed(runtime.heap->gc, 1);
    // cover insertion, prefix copy/cache reuse, and spreads into a populated map.
    for (Item scalar : scalars) for (int count = 1; count <= 5; count += 4)
    for (int seeded = 0; seeded <= 1; seeded++) for (int replay = 0; replay < 2; replay++) {
        RootFrame roots(3);
        Rooted<Item> source(roots, map_literal_begin());
        Rooted<Item> target(roots, map_literal_begin());
        Rooted<Item> key(roots, ItemNull);
        // fill the destination's initial 32-byte buffer so even one inserted field grows it.
        for (int i = 0; i < seeded * 4; i++) {
            key.set({.item = s2it(heap_create_name(&"wxyz"[i], 1))});
            ASSERT_EQ(get_type_id(map_literal_put(target.get(), key.get(), scalar)), LMD_TYPE_MAP);
        }
        for (int i = 0; i < count; i++) {
            key.set({.item = s2it(heap_create_name(&"abcde"[i], 1))});
            // put the final buffer at the nursery start so reuse overwrites stale borrows.
            if (i + 1 == count) heap_gc_collect();
            ASSERT_EQ(get_type_id(map_literal_put(source.get(), key.get(), scalar)), LMD_TYPE_MAP);
        }
        void* previous = source.get().map->data;
        gc_set_force_collect_interval(runtime.heap->gc, 1);
        Item result = map_literal_spread(target.get(), source.get());
        gc_set_force_collect_interval(runtime.heap->gc, 0);
        ASSERT_EQ(result.map, target.get().map);
        EXPECT_NE(previous, source.get().map->data);
        EXPECT_EQ(target.get().map->type ? ((TypeMap*)target.get().map->type)->length : 0,
            count + seeded * 4);
        // each projection must own the exact payload, including cold double bits (D6.2.2).
        FOR_EACH_MAP_FIELD((TypeMap*)source.get().map->type, field) {
            key.set({.item = s2it(heap_create_name(field->name->str, field->name->length))});
            Item value = fn_index(target.get(), key.get());
            ASSERT_EQ(get_type_id(value), get_type_id(scalar));
            uint64_t actual = 0, expected = 0;
            lambda_item_adopt_scalar_home(value, &actual);
            lambda_item_adopt_scalar_home(scalar, &expected);
            EXPECT_EQ(actual, expected) << count << ":" << seeded << ":" << replay;
        }
    }
}

TEST_F(RuntimeMemoryLifetimeTest, NestedArraySpreadSurvivesCollectionDuringGrowth) {
    RootFrame roots(4);
    Rooted<Array*> inner(roots, array());
    Rooted<Array*> source(roots, array());
    Rooted<Array*> target(roots, array());
    Rooted<Item> text(roots, {.item = s2it(heap_strcpy("spread", 6))});
    int64_t wide = 9007199254740993LL;
    array_push_verbatim(inner.get(), {.item = l2it(&wide)});
    array_push_verbatim(inner.get(), text.get());
    inner.get()->is_spreadable = 1;
    source.get()->is_spreadable = 1;
    for (int i = 0; i < 32; i++) array_push_verbatim(source.get(), {.array = inner.get()});
    Item* previous = source.get()->items;
    gc_set_poison_freed(runtime.heap->gc, 1);
    gc_set_force_collect_interval(runtime.heap->gc, 1);
    array_push_spread(target.get(), {.array = source.get()});
    gc_set_force_collect_interval(runtime.heap->gc, 0);
    EXPECT_NE(previous, source.get()->items);
    ASSERT_EQ(target.get()->length, 64);
    for (int i = 0; i < 64; i += 2) {
        EXPECT_EQ(array_item_read(target.get(), i).get_int64(), wide);
        EXPECT_EQ(array_item_read(target.get(), i + 1).item, text.get().item);
    }
}

TEST_F(RuntimeMemoryLifetimeTest, TemplateStateFollowsReachableModelIdentity) {
    struct StateCleanup {
        ~StateCleanup() { tmpl_state_destroy(); }
    } cleanup;
    RootFrame roots(2);
    Rooted<Item> model(roots, {.item = s2it(heap_strcpy("mounted model", 13))});
    Rooted<Item> value(roots, {.item = s2it(heap_strcpy("editor state", 12))});
    // Two presentations share a model, but each keeps its own state.
    tmpl_state_set(model.get(), "editor", "document", value.get());
    tmpl_state_set(model.get(), "preview", "document", {.item = i2it(42)});
    uint64_t weak_model = model.get().item;
    uint64_t weak_value = value.get().item;
    gc_register_weak(runtime.heap->gc, &weak_model, nullptr, nullptr);
    gc_register_weak(runtime.heap->gc, &weak_value, nullptr, nullptr);

    value.set(ItemNull);
    heap_gc_collect();
    EXPECT_NE(weak_value, 0u);
    EXPECT_EQ(tmpl_state_get(model.get(), "editor", "document").item, weak_value);
    EXPECT_EQ(it2i(tmpl_state_get(model.get(), "preview", "document")), 42);

    model.set(ItemNull);
    heap_gc_collect();
    EXPECT_EQ(weak_model, 0u);
    EXPECT_EQ(weak_value, 0u);
    heap_gc_collect();
    EXPECT_EQ(hashmap_count(tmpl_state_get_map()), 0u);
    gc_unregister_weak(runtime.heap->gc, &weak_model);
    gc_unregister_weak(runtime.heap->gc, &weak_value);
}

TEST_F(RuntimeMemoryLifetimeTest, FormatterDestinationDoesNotAccumulateInRuntimePool) {
    const size_t length = 1024 * 1024;
    char* bytes = (char*)mem_alloc(length, MEM_CAT_CONTAINER);
    ASSERT_NE(bytes, nullptr);
    memset(bytes, 'x', length);
    RootFrame roots(3);
    Rooted<Item> source(roots, {.item = s2it(heap_strcpy(bytes, length))});
    mem_free(bytes);
    Rooted<Item> format(roots, {.item = y2it(heap_create_symbol("json", 4))});
    Rooted<Item> output(roots, ItemNull);
    PoolStats before{}, after{};
    pool_get_detailed_stats(runtime.heap->pool, &before);
    for (int i = 0; i < 64; i++) {
        output.set(fn_format2(source.get(), format.get()));
        ASSERT_EQ(get_type_id(output.get()), LMD_TYPE_STRING);
        EXPECT_EQ(output.get().get_safe_string()->len, length + 2);
        output.set(ItemNull);
        heap_gc_collect();
    }
    pool_get_detailed_stats(runtime.heap->pool, &after);
    EXPECT_EQ(after.live_bytes, before.live_bytes);
}

TEST_F(RuntimeMemoryLifetimeTest, BinaryPressureCollectsDiscardedBodiesAndAliasesChargeOnce) {
    char* bytes = (char*)mem_alloc(2 * 1024 * 1024, MEM_CAT_CONTAINER);
    ASSERT_NE(bytes, nullptr);
    memset(bytes, 0x5a, 2 * 1024 * 1024);
    RootFrame roots(2);
    Rooted<Item> source(roots, ItemNull);
    Rooted<Item> slice(roots, ItemNull);
    for (int i = 0; i < 128; i++) {
        Binary* body = heap_binary_from_bytes(bytes, 2 * 1024 * 1024);
        ASSERT_NE(body, nullptr);
        source.set({.item = x2it(body)});
        slice.set({.item = x2it(heap_binary_slice(body, 1, 1024))});
        EXPECT_EQ(binary_data(slice.get().get_safe_binary())[0], 0x5a);
        source.set(ItemNull);
        slice.set(ItemNull);
    }
    mem_free(bytes);
    gc_external_stats_t stats = gc_heap_get_external_stats(runtime.heap->gc);
    EXPECT_GT(stats.pressure_collections, 0u);
    EXPECT_LE(stats.peak_bytes, (size_t)GC_EXTERNAL_PRESSURE_THRESHOLD);
    EXPECT_EQ(stats.allocation_count, 128u);
    heap_gc_collect();
    EXPECT_EQ(gc_heap_get_external_stats(runtime.heap->gc).live_bytes, 0u);
}

static void release_test_storage(void* storage) { byte_storage_release((ByteStorage*)storage); }

TEST_F(RuntimeMemoryLifetimeTest, NativeStorageCanOutliveHeapAndReleaseOnAnotherThread) {
    ByteStorage* storage = byte_storage_alloc(4096, MEM_CAT_CONTAINER);
    ASSERT_NE(storage, nullptr);
    Binary* view = heap_binary_from_storage(storage, 0, 4096, false);
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(gc_heap_get_external_stats(runtime.heap->gc).live_bytes, 4096u);
    heap_destroy();
    EXPECT_EQ(byte_storage_ref_count(storage), 1);
    uv_thread_t worker;
    ASSERT_EQ(uv_thread_create(&worker, release_test_storage, storage), 0);
    ASSERT_EQ(uv_thread_join(&worker), 0);
}

TEST_F(RuntimeMemoryLifetimeTest, ParsedValuesOwnAllEscapingBytesAndSharedRuntimeShapes) {
    RootFrame roots(3);
    const char* json = "{\"a\":[1,\"value\"],\"b\":true}";
    Rooted<Item> source(roots, {.item = s2it(heap_strcpy(json, strlen(json)))});
    Rooted<Item> type(roots, {.item = y2it(heap_create_symbol("json", 4))});
    Rooted<Item> value(roots, fn_parse2(source.get(), type.get()));
    ASSERT_EQ(get_type_id(value.get()), LMD_TYPE_MAP);
    heap_gc_collect();
    Item rendered = fn_format2(value.get(), type.get());
    ASSERT_EQ(get_type_id(rendered), LMD_TYPE_STRING);
    EXPECT_STREQ(rendered.get_safe_string()->chars, "{\n  \"a\": [\n    1,\n    \"value\"\n  ],\n  \"b\": true\n}");
}

#include "../../lambda/mir/mir.h"
#include "../../lambda/mir/mir-gen.h"

static MIR_context_t memory_test_mir_context(MIR_item_t* function, bool generate) {
    MIR_context_t ctx = MIR_init();
    if (!ctx) return nullptr;
    MIR_gen_init(ctx);
    MIR_module_t module = MIR_new_module(ctx, "seal_test");
    MIR_type_t result = MIR_T_I64;
    *function = MIR_new_func(ctx, "answer", 1, &result, 0);
    MIR_append_insn(ctx, *function, MIR_new_ret_insn(ctx, 1, MIR_new_int_op(ctx, 42)));
    MIR_finish_func(ctx);
    MIR_finish_module(ctx);
    MIR_load_module(ctx, module);
    if (generate) { MIR_link(ctx, MIR_set_gen_interface, nullptr); MIR_gen(ctx, *function); }
    return ctx;
}

TEST(RuntimeMirLifetime, SealedCodeSurvivesLaterCompilationAndPendingCodeKeepsGenerator) {
    MIR_item_t first = nullptr, later = nullptr;
    MIR_context_t ctx = memory_test_mir_context(&first, true);
    ASSERT_NE(ctx, nullptr);
    auto entry = (int64_t (*)(void))first->u.func->machine_code;
    ASSERT_NE(entry, nullptr);
    bool initialized = true;
    ASSERT_TRUE(jit_seal_generated_context(ctx, &initialized));
    EXPECT_FALSE(initialized);
    EXPECT_EQ(entry(), 42);
    MIR_context_t next = memory_test_mir_context(&later, false);
    ASSERT_NE(next, nullptr);
    bool next_initialized = true;
    EXPECT_FALSE(jit_seal_generated_context(next, &next_initialized));
    EXPECT_TRUE(next_initialized);
    MIR_link(next, MIR_set_gen_interface, nullptr);
    ASSERT_NE(MIR_gen(next, later), nullptr);
    EXPECT_TRUE(jit_seal_generated_context(next, &next_initialized));
    EXPECT_EQ(entry(), 42);
    EXPECT_FALSE(jit_seal_generated_context(ctx, &initialized));
    MIR_finish(next);
    MIR_finish(ctx);
}

#include "lib/mem_context.h"

static void memory_test_input_owners(size_t* count, size_t* used) {
    *count = *used = 0;
    MemSnapshot* snapshot = mem_snapshot_capture(nullptr);
    ASSERT_NE(snapshot, nullptr);
    for (uint32_t i = 0; i < snapshot->count; i++) {
        const MemStatSample* sample = &snapshot->samples[i];
        if (sample->kind == MEM_KIND_ARENA && sample->role == MEM_ROLE_INPUT) {
            (*count)++;
            *used += sample->bytes_in_use;
        }
    }
    mem_snapshot_free(snapshot);
}

TEST_F(RuntimeMemoryLifetimeTest, DiscardedParsesDoNotRetainInputArenas) {
    const size_t payload = 65536;
    char* bytes = (char*)mem_alloc(payload + 9, MEM_CAT_CONTAINER);
    ASSERT_NE(bytes, nullptr);
    memcpy(bytes, "{\"x\":\"", 6);
    memset(bytes + 6, 'x', payload);
    memcpy(bytes + 6 + payload, "\"}", 3);
    RootFrame roots(3);
    Rooted<Item> source(roots, {.item = s2it(heap_strcpy(bytes, payload + 8))});
    mem_free(bytes);
    Rooted<Item> type(roots, {.item = y2it(heap_create_symbol("json", 4))});
    Rooted<Item> value(roots, fn_parse2(source.get(), type.get()));
    ASSERT_EQ(get_type_id(value.get()), LMD_TYPE_MAP);
    size_t before_count = 0, before_used = 0, after_count = 0, after_used = 0;
    memory_test_input_owners(&before_count, &before_used);
    gc_set_force_collect_interval(runtime.heap->gc, 1);
    for (int i = 0; i < 64; i++) {
        value.set(fn_parse2(source.get(), type.get()));
        ASSERT_EQ(get_type_id(value.get()), LMD_TYPE_MAP);
    }
    gc_set_force_collect_interval(runtime.heap->gc, 0);
    heap_gc_collect();
    memory_test_input_owners(&after_count, &after_used);
    EXPECT_EQ(after_count, before_count);
    EXPECT_EQ(after_used, before_used);
}

TEST_F(RuntimeMemoryLifetimeTest, MarkdownParseReleasesInputAndKeepsParsedContent) {
    const char* markdown = "## Heading\n\nA **bold** word.\n";
    RootFrame roots(3);
    Rooted<Item> source(roots, {.item = s2it(heap_strcpy(markdown, strlen(markdown)))});
    Rooted<Item> type(roots, {.item = y2it(heap_create_symbol("markdown", 8))});
    // The first parse initializes shared runtime shapes; repeats only allocate values.
    Rooted<Item> value(roots, fn_parse2(source.get(), type.get()));
    ASSERT_EQ(get_type_id(value.get()), LMD_TYPE_ELEMENT);
    size_t before_count = 0, before_used = 0, after_count = 0, after_used = 0;
    memory_test_input_owners(&before_count, &before_used);
    gc_set_force_collect_interval(runtime.heap->gc, 1);
    for (int i = 0; i < 16; i++) {
        value.set(fn_parse2(source.get(), type.get()));
        ASSERT_EQ(get_type_id(value.get()), LMD_TYPE_ELEMENT);
    }
    gc_set_force_collect_interval(runtime.heap->gc, 0);
    heap_gc_collect();
    memory_test_input_owners(&after_count, &after_used);
    EXPECT_EQ(after_count, before_count);
    EXPECT_EQ(after_used, before_used);
    Item rendered = fn_format2(value.get(), type.get());
    ASSERT_EQ(get_type_id(rendered), LMD_TYPE_STRING);
    EXPECT_NE(strstr(rendered.get_safe_string()->chars, "A **bold** word."), nullptr);
}

TEST_F(RuntimeMemoryLifetimeTest, GeneralAndAutomaticParsesReleaseInputsAndKeepValues) {
    struct ParseCase { const char* format; const char* source; };
    const ParseCase cases[] = {
        {nullptr, "{\"key\":\"value\",\"count\":3}"},
        {"auto", "{\"key\":\"value\",\"count\":3}"},
        {"json", "{\"key\":\"value\",\"count\":3}"},
        {"mark", "{key: \"value\", count: 3}"},
        {"markdown", "## Heading\n\nA **bold** word.\n"},
        {"yaml", "key: value\ncount: 3\n"},
        {"toml", "key = \"value\"\ncount = 3\n"},
        {"ini", "[section]\nkey=value\n"},
        {"csv", "key,count\nvalue,3\n"},
        {"xml", "<root key=\"value\"><child>content</child></root>"},
        {"html", "<p key=\"value\">content</p>"},
        {"binary", "value"},
    };
    for (const ParseCase& sample : cases) {
        SCOPED_TRACE(sample.format ? sample.format : "implicit auto");
        RootFrame roots(5);
        Rooted<Item> source(roots, {.item = s2it(heap_strcpy(sample.source, strlen(sample.source)))});
        Rooted<Item> format(roots, sample.format
            ? (Item){.item = y2it(heap_create_symbol(sample.format, strlen(sample.format)))} : ItemNull);
        Rooted<Item> value(roots, fn_parse2(source.get(), format.get()));
        ASSERT_FALSE(item_is_error(value.get()));
        Rooted<Item> rendered(roots, fn_format1(value.get()));
        ASSERT_EQ(get_type_id(rendered.get()), LMD_TYPE_STRING);
        Rooted<Item> again(roots, ItemNull);
        size_t before_count, before_used, after_count, after_used;
        memory_test_input_owners(&before_count, &before_used);
        gc_set_force_collect_interval(runtime.heap->gc, 1);
        for (int i = 0; i < 8; i++) {
            value.set(fn_parse2(source.get(), format.get()));
            ASSERT_FALSE(item_is_error(value.get()));
            heap_gc_collect();
            again.set(fn_format1(value.get()));
            ASSERT_EQ(get_type_id(again.get()), LMD_TYPE_STRING);
            EXPECT_STREQ(again.get().get_chars(), rendered.get().get_chars());
        }
        gc_set_force_collect_interval(runtime.heap->gc, 0);
        memory_test_input_owners(&after_count, &after_used);
        EXPECT_EQ(after_count, before_count);
        EXPECT_EQ(after_used, before_used);
    }
}

TEST_F(RuntimeMemoryLifetimeTest, ScopedXmlKeepsNamespacesFlavorsAndDiagnostics) {
    // qualified fields use the context's private-shape allocator.
    runtime.pool = runtime.heap->pool;
    const char* xml = "<p:root xmlns:p=\"urn:root\" xmlns:q=\"urn:attr\" q:key=\"value\"> x </p:root>";
    RootFrame roots(5);
    Rooted<Item> source(roots, {.item = s2it(heap_strcpy(xml, strlen(xml)))});
    Rooted<Item> options(roots, map_literal_begin());
    map_literal_put(options.get(), {.item = y2it(heap_create_symbol("type", 4))},
        {.item = y2it(heap_create_symbol("xml", 3))});
    map_literal_put(options.get(), {.item = y2it(heap_create_symbol("flavor", 6))},
        {.item = y2it(heap_create_symbol("strict", 6))});
    Rooted<Item> value(roots, fn_parse2(source.get(), options.get()));
    ASSERT_EQ(get_type_id(value.get()), LMD_TYPE_ELEMENT);
    heap_gc_collect();
    ASSERT_EQ(value.get().element->length, 1);
    ASSERT_EQ(get_type_id(value.get().element->items[0]), LMD_TYPE_ELEMENT);
    TypeElmt* shape = (TypeElmt*)value.get().element->items[0].element->type;
    ASSERT_NE(shape->ns, nullptr);
    EXPECT_STREQ(shape->ns->original, "urn:root");
    EXPECT_STREQ(shape->ns->name_prefix, "p");
    Rooted<Item> rendered(roots, fn_format2(value.get(), {.item = y2it(heap_create_symbol("xml", 3))}));
    ASSERT_EQ(get_type_id(rendered.get()), LMD_TYPE_STRING);
    EXPECT_NE(strstr(rendered.get().get_chars(), "q:key=\"value\""), nullptr);
    size_t before_count, before_used, after_count, after_used;
    memory_test_input_owners(&before_count, &before_used);
    const char invalid[] = "<p:root/>";
    source.set({.item = s2it(heap_strcpy(invalid, sizeof(invalid) - 1))});
    Rooted<Item> failure(roots, fn_parse2(source.get(), options.get()));
    ASSERT_TRUE(item_is_error(failure.get()));
    heap_gc_collect();
    ASSERT_NE(it2err(failure.get()), nullptr);
    EXPECT_GT(it2err(failure.get())->message_length, 0u);
    memory_test_input_owners(&after_count, &after_used);
    EXPECT_EQ(after_count, before_count);
    EXPECT_EQ(after_used, before_used);
}

#include "lambda/io/fs_node.hpp"

TEST_F(RuntimeMemoryLifetimeTest, ParsedArchiveDescendantsOwnLazyInputsUntilLastWrapperDies) {
    const char* json = "{\"key\":\"value\"}";
    ZipOutputEntry entry = {"data.json", (const uint8_t*)json, strlen(json), 0100644, 0, false};
    ArrayList* entries = arraylist_new(1);
    arraylist_append(entries, &entry);
    StrBuf* bytes = strbuf_new();
    ZipError error = {};
    ASSERT_TRUE(zip_write_entries(entries, nullptr, bytes, &error));
    RootFrame roots(6);
    Rooted<Item> source(roots, heap_binary_value_from_bytes(bytes->str, bytes->length));
    strbuf_free(bytes);
    arraylist_free(entries);
    Rooted<Item> format(roots, {.item = y2it(heap_create_symbol("zip", 3))});
    Rooted<Item> archive(roots, ItemNull);
    Rooted<Item> children(roots, ItemNull);
    Rooted<Item> member(roots, ItemNull);
    Rooted<Item> value(roots, ItemNull);
    // warm shared shapes before comparing retained parser owners.
    archive.set(fn_parse2(source.get(), format.get()));
    children.set(fn_content(archive.get()));
    member.set(varray_get(children.get().varray, 0));
    value.set(fn_parse2(member.get(), ItemNull));
    archive.set(ItemNull); children.set(ItemNull); member.set(ItemNull); value.set(ItemNull);
    heap_gc_collect();
    size_t before_count, before_used, after_count, after_used;
    memory_test_input_owners(&before_count, &before_used);
    size_t external_before = gc_heap_get_external_stats(runtime.heap->gc).live_bytes;
    gc_set_force_collect_interval(runtime.heap->gc, 1);
    for (int i = 0; i < 8; i++) {
        archive.set(fn_parse2(source.get(), i & 1 ? format.get() : ItemNull));
        ASSERT_EQ(get_type_id(archive.get()), LMD_TYPE_VELMT);
        ASSERT_TRUE(fs_node_is(archive.get()));
        EXPECT_GT(gc_heap_get_external_stats(runtime.heap->gc).live_bytes, external_before);
        children.set(fn_content(archive.get()));
        ASSERT_EQ(get_type_id(children.get()), LMD_TYPE_VARRAY);
        archive.set(ItemNull);
        heap_gc_collect();
        member.set(varray_get(children.get().varray, 0));
        ASSERT_EQ(get_type_id(member.get()), LMD_TYPE_VELMT);
        children.set(ItemNull);
        heap_gc_collect();
        value.set(fn_parse2(member.get(), ItemNull));
        ASSERT_EQ(get_type_id(value.get()), LMD_TYPE_MAP);
        member.set(ItemNull);
        heap_gc_collect();
        Item field = fn_index(value.get(), {.item = s2it(heap_strcpy("key", 3))});
        ASSERT_EQ(get_type_id(field), LMD_TYPE_STRING);
        EXPECT_STREQ(field.get_chars(), "value");
        value.set(ItemNull);
        heap_gc_collect();
        memory_test_input_owners(&after_count, &after_used);
        EXPECT_EQ(after_count, before_count);
        EXPECT_EQ(after_used, before_used);
        EXPECT_EQ(gc_heap_get_external_stats(runtime.heap->gc).live_bytes, external_before);
    }
    gc_set_force_collect_interval(runtime.heap->gc, 0);
}

TEST_F(RuntimeMemoryLifetimeTest, HtmlFragmentValuesOutliveTheirScopedParser) {
    RootFrame roots(2);
    const char* html = "<p class=\"value\">content</p>";
    Rooted<Item> source(roots, {.item = s2it(heap_strcpy(html, strlen(html)))});
    Rooted<Item> value(roots, fn_parse_html_fragment1(source.get()));
    ASSERT_EQ(get_type_id(value.get()), LMD_TYPE_ELEMENT);
    size_t before_count, before_used, after_count, after_used;
    memory_test_input_owners(&before_count, &before_used);
    gc_set_force_collect_interval(runtime.heap->gc, 1);
    for (int i = 0; i < 8; i++) {
        value.set(fn_parse_html_fragment1(source.get()));
        ASSERT_EQ(get_type_id(value.get()), LMD_TYPE_ELEMENT);
        heap_gc_collect();
    }
    gc_set_force_collect_interval(runtime.heap->gc, 0);
    memory_test_input_owners(&after_count, &after_used);
    EXPECT_EQ(after_count, before_count);
    EXPECT_EQ(after_used, before_used);
    ASSERT_EQ(value.get().element->length, 1);
    ASSERT_EQ(get_type_id(value.get().element->items[0]), LMD_TYPE_ELEMENT);
}

TEST_F(RuntimeMemoryLifetimeTest, ScopedYamlCopyPreservesAliasSharing) {
    const char* yaml = "node: &value {key: value}\nagain: *value\n";
    RootFrame roots(5);
    Rooted<Item> source(roots, {.item = s2it(heap_strcpy(yaml, strlen(yaml)))});
    Rooted<Item> format(roots, {.item = y2it(heap_create_symbol("yaml", 4))});
    gc_set_force_collect_interval(runtime.heap->gc, 1);
    Rooted<Item> value(roots, fn_parse2(source.get(), format.get()));
    ASSERT_EQ(get_type_id(value.get()), LMD_TYPE_MAP);
    Rooted<Item> node(roots, fn_index(value.get(), {.item = s2it(heap_strcpy("node", 4))}));
    Rooted<Item> again(roots, fn_index(value.get(), {.item = s2it(heap_strcpy("again", 5))}));
    ASSERT_EQ(get_type_id(node.get()), LMD_TYPE_MAP);
    EXPECT_EQ(node.get().map, again.get().map);
    value.set(ItemNull);
    heap_gc_collect();
    Item field = fn_index(again.get(), {.item = s2it(heap_strcpy("key", 3))});
    ASSERT_EQ(get_type_id(field), LMD_TYPE_STRING);
    EXPECT_STREQ(field.get_chars(), "value");
    gc_set_force_collect_interval(runtime.heap->gc, 0);
}

struct MemoryTestSharedStorage {
    ByteStorage* storage;
    size_t charged;
    bool valid;
};

static void memory_test_share_storage(void* data) {
    MemoryTestSharedStorage* shared = (MemoryTestSharedStorage*)data;
    EvalContext other{};
    if (!eval_context_init(&other)) return;
    heap_init();
    if (other.heap) {
        Binary* view = heap_binary_from_storage(shared->storage, 0, shared->storage->capacity, false);
        shared->valid = view && binary_data(view)[0] == 0x5a;
        shared->charged = gc_heap_get_external_stats(other.heap->gc).live_bytes;
        heap_destroy();
    }
    context_capsule_destroy_all(&other);
    eval_context_shutdown(&other);
}

TEST_F(RuntimeMemoryLifetimeTest, SharedBackingHasIndependentHeapAdmissionAndSafeOwnerRetirement) {
    ByteStorage* storage = byte_storage_alloc(4096, MEM_CAT_CONTAINER);
    ASSERT_NE(storage, nullptr);
    memset(storage->data, 0x5a, storage->capacity);
    RootFrame roots(1);
    Rooted<Item> view(roots, {.item = x2it(heap_binary_from_storage(storage, 0, 4096, false))});
    ASSERT_EQ(get_type_id(view.get()), LMD_TYPE_BINARY);
    MemoryTestSharedStorage shared{storage, 0, false};
    uv_thread_t worker;
    ASSERT_EQ(uv_thread_create(&worker, memory_test_share_storage, &shared), 0);
    ASSERT_EQ(uv_thread_join(&worker), 0);
    EXPECT_TRUE(shared.valid);
    EXPECT_EQ(shared.charged, 4096u);
    EXPECT_EQ(gc_heap_get_external_stats(runtime.heap->gc).live_bytes, 4096u);
    EXPECT_EQ(binary_data(view.get().get_safe_binary())[0], 0x5a);
    view.set(ItemNull);
    heap_gc_collect();
    byte_storage_release(storage);
    EXPECT_EQ(gc_heap_get_external_stats(runtime.heap->gc).live_bytes, 0u);
}

#include "lib/file.h"
#include "lib/strbuf.h"
#ifdef __APPLE__
#include <mach/mach.h>
#endif

// Test-only retained-host checkpoints keep profiling out of the script API and timed runs.
static void memory_test_checkpoint(const char* path, const char* phase, gc_heap_t* gc) {
    uint64_t rss = 0, footprint = 0;
#ifdef __APPLE__
    task_vm_info_data_t vm{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vm, &count) == KERN_SUCCESS) {
        rss = vm.resident_size;
        footprint = vm.phys_footprint;
    }
#endif
    gc_memory_stats_t memory = gc_heap_get_memory_stats(gc);
    gc_external_stats_t external = gc_heap_get_external_stats(gc);
    MemSnapshot* snapshot = mem_snapshot_capture(nullptr);
    ASSERT_NE(snapshot, nullptr);
    StrBuf* report = strbuf_new();
    ASSERT_NE(report, nullptr);
    strbuf_append_format(report,
        "{\"phase\":\"%s\",\"rss\":%llu,\"footprint\":%llu,\"collections\":%zu,"
        "\"object_capacity\":%zu,\"object_used\":%zu,\"nursery_capacity\":%zu,\"nursery_used\":%zu,"
        "\"tenured_capacity\":%zu,\"tenured_used\":%zu,\"external_live\":%zu,\"external_peak\":%zu,"
        "\"physical_live\":%llu,\"input_arenas\":[",
        phase, (unsigned long long)rss, (unsigned long long)footprint, gc->collections,
        memory.object_capacity, memory.object_used, memory.nursery_capacity, memory.nursery_used,
        memory.tenured_capacity, memory.tenured_used, external.live_bytes, external.peak_bytes,
        (unsigned long long)snapshot->physical_total_in_use);
    bool comma = false;
    for (uint32_t i = 0; i < snapshot->count; i++) {
        const MemStatSample* sample = &snapshot->samples[i];
        if (sample->kind != MEM_KIND_ARENA || sample->role != MEM_ROLE_INPUT) continue;
        strbuf_append_format(report, "%s%llu", comma ? "," : "", (unsigned long long)sample->bytes_in_use);
        comma = true;
    }
    strbuf_append_str(report, "]}\n");
    EXPECT_EQ(append_binary_file(path, report->str, report->length), 0);
    strbuf_free(report);
    mem_snapshot_free(snapshot);
}

TEST(RuntimeMemoryProfile, DISABLED_RetainedSyncRepository) {
    const char* script = getenv("LAMBDA_SYNC_PROFILE_SCRIPT");
    const char* report = getenv("LAMBDA_SYNC_PROFILE_REPORT");
    if (!script || !report) GTEST_SKIP() << "provide isolated fixture script and report paths under temp/";
    Runtime runtime{};
    runtime_init(&runtime);
    Input* output = run_script_mir(&runtime, nullptr, (char*)script, true);
    ASSERT_NE(output, nullptr);
    EXPECT_NE(get_type_id(output->root), LMD_TYPE_ERROR);
    EvalContext* owner = runtime_get_eval_context(&runtime);
    ASSERT_TRUE(owner && owner->heap && owner->heap->gc);
    memory_test_checkpoint(report, "returned", owner->heap->gc);
    ASSERT_TRUE(eval_context_matches(owner));
    heap_gc_collect();
    memory_test_checkpoint(report, "collected", owner->heap->gc);
    runtime_cleanup(&runtime);
    pool_destroy(output->pool);
}

TEST_F(RuntimeMemoryLifetimeTest, OversizedBackingPreflightsOnceBeforeItsAllocation) {
    const size_t length = GC_EXTERNAL_PRESSURE_THRESHOLD * 2;
    char* bytes = (char*)mem_alloc(length, MEM_CAT_CONTAINER);
    ASSERT_NE(bytes, nullptr);
    memset(bytes, 0x5a, length);
    size_t before = gc_heap_get_external_stats(runtime.heap->gc).pressure_collections;
    Binary* body = heap_binary_from_bytes(bytes, length);
    mem_free(bytes);
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(binary_data(body)[length-1], 0x5a);
    EXPECT_EQ(gc_heap_get_external_stats(runtime.heap->gc).pressure_collections, before + 1);
}
