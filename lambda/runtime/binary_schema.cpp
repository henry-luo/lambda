#include "binary_schema.hpp"
#include "lambda/core/binary.h"
#include "lambda/io/mark_builder.hpp"
#include "heap_api.h"
#include "lambda-number-runtime.hpp"
#include "../lambda.hpp"
#include "lambda-error.h"
#include "gc/gc_heap.h"
#include "parser/lambda_rd_parser.h"
#include "lib/mem.h"
#include "lib/log.h"

struct BinarySchemaOwner {
    size_t references;
    uint64_t generation;
    bool valid;
    Pool* bindings;
};

struct BinarySchemaView {
    const BinarySchema* schema;
    const void* record;
    BinarySchemaOwner* owner;
    uint64_t generation;
    Item binary;
    size_t offset;
    BinarySchemaEndian endian;
};

struct BinarySchemaSpan {
    const BinarySchemaField* field;
    const void* items;
    uint64_t count;
    BinarySchemaOwner* owner;
    uint64_t generation;
    Item binary;
    size_t offset;
    BinarySchemaEndian endian;
};

static bool binary_schema_is_span(BinaryFieldKind kind) {
    return kind == BINARY_FIELD_SPAN || kind == BINARY_FIELD_BYTES;
}

bool binary_schema_parse_count(StrView brackets, uint64_t* fixed, StrView* field) {
    *field = {};
    *fixed = 0;
    if (brackets.length < 3 || brackets.str[0] != '[' || brackets.str[brackets.length - 1] != ']') return false;
    const char* source = brackets.str + 1;
    LambdaLexer lexer;
    lambda_lexer_init(&lexer, source, brackets.length - 2);
    auto next = [&lexer]() {
        LambdaToken token;
        do { token = lambda_lexer_next(&lexer); } while (token.kind == LAMBDA_TOK_NEWLINE);
        return token;
    };
    LambdaToken count = next();
    if (next().kind != LAMBDA_TOK_EOF) return false;
    if (lambda_token_is_data_name(count.kind)) {
        *field = {source + count.span.start_byte, count.span.end_byte - count.span.start_byte};
        return true;
    }
    if (count.kind != LAMBDA_TOK_INTEGER) return false;
    for (size_t i = count.span.start_byte; i < count.span.end_byte; i++) {
        if (source[i] == '_') continue;
        uint64_t digit = (uint64_t)(source[i] - '0');
        if (digit > 9 || *fixed > (UINT64_MAX - digit) / 10) return false;
        *fixed = *fixed * 10 + digit;
    }
    return *fixed <= INT64_MAX;
}
static uint64_t binary_schema_bits(const void* slot, size_t width, BinarySchemaEndian endian);
static const char* binary_schema_span_region(const BinarySchemaField& field,
    const void* record, const void** items, uint64_t* count);

static Item binary_schema_error(const char* message) {
    log_error("BINARY_SCHEMA_ACCESS: %s", message);
    return err2it_or_error(err_create_heap(ERR_INVALID_OPERATION, message, nullptr));
}

BinarySchemaOwner* binary_schema_owner_create() {
    BinarySchemaOwner* owner = (BinarySchemaOwner*)mem_calloc(
        1, sizeof(BinarySchemaOwner), MEM_CAT_CONTAINER);
    if (owner) {
        owner->references = 1;
        owner->generation = 1;
        owner->valid = true;
    }
    return owner;
}

void binary_schema_owner_invalidate(BinarySchemaOwner* owner) {
    if (!owner || !owner->valid) return;
    owner->valid = false;
    owner->generation++;
}

void binary_schema_owner_release(BinarySchemaOwner* owner) {
    if (owner && --owner->references == 0) {
        if (owner->bindings) pool_destroy(owner->bindings);
        mem_free(owner);
    }
}

static const BinarySchema* binary_schema_bind_native_depth(BinarySchemaOwner* owner,
        const BinarySchema* declared, const BinarySchema* native, Item* error, size_t depth) {
    if (!owner || !owner->valid || !declared || !native || !declared->binding ||
            !native->binding || declared->endian != BINARY_SCHEMA_NATIVE ||
            (!declared->fields && declared->field_count) || (!native->fields && native->field_count) ||
            declared->field_count > SIZE_MAX / sizeof(BinarySchemaField) ||
            declared->binding_abi != BINARY_SCHEMA_BINDING_ABI ||
            native->binding_abi != declared->binding_abi ||
            (!!declared->binding_version != !!native->binding_version) ||
            (native->binding_version && strcmp(declared->binding_version, native->binding_version) != 0) ||
            strcmp(declared->binding, native->binding) != 0 || depth >= 64) {
        *error = binary_schema_error("native binary schema binding or nesting is incompatible");
        return nullptr;
    }
    BinarySchema* bound = (BinarySchema*)pool_calloc(owner->bindings, sizeof(BinarySchema));
    BinarySchemaField* fields = (BinarySchemaField*)pool_calloc(owner->bindings,
        declared->field_count * sizeof(BinarySchemaField));
    if (!bound || (!fields && declared->field_count)) {
        *error = binary_schema_error("cannot allocate native binary schema binding");
        return nullptr;
    }
    *bound = *declared;
    bound->fields = fields;
    bound->byte_size = native->byte_size;
    bound->endian = BINARY_SCHEMA_NATIVE;
    bound->identity = declared;
    for (size_t i = 0; i < declared->field_count; i++) {
        const BinarySchemaField& wanted = declared->fields[i];
        const BinarySchemaField* found = nullptr;
        for (size_t j = 0; j < native->field_count; j++) {
            if (strcmp(wanted.name, native->fields[j].name) == 0) {
                found = &native->fields[j]; break;
            }
        }
        if (!found || !found->locate || found->kind != wanted.kind ||
                (wanted.kind != BINARY_FIELD_RECORD && !binary_schema_is_span(wanted.kind) &&
                 wanted.kind != BINARY_FIELD_REFERENCE && found->storage_size != wanted.storage_size)) {
            *error = binary_schema_error("native binary schema field type or width is incompatible");
            return nullptr;
        }
        if (wanted.kind == BINARY_FIELD_ITEM && wanted.logical_type && wanted.logical_type != &TYPE_ANY &&
                wanted.logical_type != found->logical_type) {
            *error = binary_schema_error("native boxed field logical type is incompatible");
            return nullptr;
        }
        if (wanted.kind == BINARY_FIELD_REFERENCE && (!wanted.target || !found->target || !found->dereference)) {
            *error = binary_schema_error("native reference binding has no typed target");
            return nullptr;
        }
        fields[i] = *found;
        fields[i].nullable = wanted.nullable;
        fields[i].logical_type = wanted.logical_type;
        if (binary_schema_is_span(wanted.kind)) {
            size_t width = 0;
            bool scalar = binary_schema_scalar_width(found->element_kind, &width);
            if (!found->dereference || !found->extent || !found->stride ||
                    wanted.element_kind != found->element_kind ||
                    (scalar && found->stride != width) ||
                    (!scalar && found->element_kind != BINARY_FIELD_RECORD) ||
                    (!wanted.has_fixed_count && (!wanted.count_field || !found->count_field ||
                        strcmp(wanted.count_field, found->count_field) != 0))) {
                *error = binary_schema_error("native span binding has incompatible element, count or extent");
                return nullptr;
            }
            fields[i].count_field = wanted.count_field;
            fields[i].fixed_count = wanted.fixed_count;
            fields[i].has_fixed_count = wanted.has_fixed_count;
        }
        if (wanted.target) {
            fields[i].target = binary_schema_bind_native_depth(owner, wanted.target,
                found->target, error, depth + 1);
            if (!fields[i].target) return nullptr;
            if (binary_schema_is_span(wanted.kind) && fields[i].stride != fields[i].target->byte_size) {
                *error = binary_schema_error("native span stride disagrees with its record binding");
                return nullptr;
            }
        }
    }
    for (size_t i = 0; i < bound->field_count; i++) {
        BinarySchemaField& field = fields[i];
        if (!binary_schema_is_span(field.kind) || field.has_fixed_count) continue;
        for (size_t j = 0; j < bound->field_count; j++) {
            if (strcmp(fields[j].name, field.count_field) == 0) field.count_binding = &fields[j];
        }
        if (!field.count_binding || field.count_binding->kind < BINARY_FIELD_I8 ||
                field.count_binding->kind > BINARY_FIELD_U64) {
            *error = binary_schema_error("native span count must name an admitted integer field");
            return nullptr;
        }
    }
    return bound;
}

const BinarySchema* binary_schema_bind_native(BinarySchemaOwner* owner,
        const BinarySchema* declared, const BinarySchema* native, Item* error) {
    if (!error) return nullptr;
    *error = ItemNull;
    if (owner && !owner->bindings) owner->bindings = pool_create();
    if (!owner || !owner->bindings) {
        *error = binary_schema_error("native binary schema owner has no binding storage");
        return nullptr;
    }
    return binary_schema_bind_native_depth(owner, declared, native, error, 0);
}

static bool binary_schema_view_valid(const BinarySchemaView* view) {
    return view && view->schema && (!view->owner ||
        (view->owner->valid && view->generation == view->owner->generation));
}

static VirtualOpStatus binary_schema_failed(Item* out, const char* message) {
    if (out) *out = binary_schema_error(message);
    return VIRTUAL_OP_ERROR;
}

static void binary_schema_destroy(void* data) {
    BinarySchemaView* view = (BinarySchemaView*)data;
    if (!view) return;
    binary_schema_owner_release(view->owner);
    mem_free(view);
}

template<class Visitor>
static bool binary_schema_visit_items(const BinarySchema* schema, const void* record,
                                     Visitor& visit, size_t depth) {
    if (!record || !schema) return true;
    if (depth >= 64) return false;
    for (size_t i = 0; i < schema->field_count; i++) {
        const BinarySchemaField& field = schema->fields[i];
        if (!field.locate) continue;
        const void* slot = field.locate(record);
        if (field.kind == BINARY_FIELD_ITEM && field.storage_size == sizeof(Item)) {
            Item item;
            memcpy(&item, slot, sizeof(item));
            if (!visit(item)) return false;
        } else if (field.kind == BINARY_FIELD_RECORD || field.kind == BINARY_FIELD_REFERENCE) {
            const void* target = field.kind == BINARY_FIELD_RECORD ? slot :
                field.dereference ? field.dereference(slot) : nullptr;
            if (!binary_schema_visit_items(field.target, target, visit, depth + 1)) return false;
        } else if (field.kind == BINARY_FIELD_SPAN && field.element_kind == BINARY_FIELD_RECORD) {
            const void* items = nullptr;
            uint64_t count = 0;
            // a malformed lazy span has no readable edges; its access reports the error.
            if (binary_schema_span_region(field, record, &items, &count)) continue;
            for (uint64_t index = 0; index < count; index++) {
                if (!binary_schema_visit_items(field.target,
                        (const uint8_t*)items + index * field.stride, visit, depth + 1)) return false;
            }
        }
    }
    return true;
}

static void binary_schema_trace(void* data, gc_heap* gc) {
    BinarySchemaView* view = (BinarySchemaView*)data;
    if (!view) return;
    gc_mark_item(gc, view->binary.item);
    auto mark = [gc](Item item) { gc_mark_item(gc, item.item); return true; };
    if (binary_schema_view_valid(view)) binary_schema_visit_items(view->schema, view->record, mark, 0);
}

static uint64_t binary_schema_version(void* data) {
    BinarySchemaView* view = (BinarySchemaView*)data;
    return view && view->owner ? view->owner->generation : 0;
}

static Item binary_schema_wrap(const BinarySchema* schema, const void* record,
                              BinarySchemaOwner* owner, Item binary, size_t offset,
                              BinarySchemaEndian parent_endian = BINARY_SCHEMA_NATIVE);

bool binary_schema_scalar_width(BinaryFieldKind kind, size_t* width) {
    switch (kind) {
    case BINARY_FIELD_BOOL: case BINARY_FIELD_I8: case BINARY_FIELD_U8:
        *width = 1; return true;
    case BINARY_FIELD_I16: case BINARY_FIELD_U16:
        *width = 2; return true;
    case BINARY_FIELD_I32: case BINARY_FIELD_U32: case BINARY_FIELD_F32:
        *width = 4; return true;
    case BINARY_FIELD_I64: case BINARY_FIELD_U64: case BINARY_FIELD_F64:
        *width = 8; return true;
    default: return false;
    }
}

static const char* binary_schema_count_value(const BinarySchemaField& field, const void* record,
        const uint8_t* bytes, BinarySchemaEndian endian, uint64_t* count) {
    *count = field.fixed_count;
    if (!field.has_fixed_count) {
        const BinarySchemaField* length = field.count_binding;
        size_t width = 0;
        if (!length || (record && !length->locate) || length->kind < BINARY_FIELD_I8 ||
                length->kind > BINARY_FIELD_U64 || !binary_schema_scalar_width(length->kind, &width) ||
                length->storage_size != width) return "binary span count binding is invalid";
        const void* slot = record ? length->locate(record) : bytes + length->offset;
        if (!slot) return "binary span count has no storage";
        uint64_t bits = binary_schema_bits(slot, width, endian);
        bool signed_count = length->kind == BINARY_FIELD_I8 || length->kind == BINARY_FIELD_I16 ||
            length->kind == BINARY_FIELD_I32 || length->kind == BINARY_FIELD_I64;
        if (signed_count && (bits & (UINT64_C(1) << (width * 8 - 1))))
            return "binary span count is negative";
        *count = bits;
    }
    return nullptr;
}

// Inline arrays are bounded by the original byte view, including for nonzero record offsets.
static const char* binary_schema_buffer_count(const BinarySchemaField& field, Binary* binary,
        size_t offset, BinarySchemaEndian endian, uint64_t* count) {
    size_t available = binary_length(binary) - offset;
    if (!field.stride || field.offset > available ||
            (!field.has_fixed_count && (!field.count_binding ||
                field.count_binding->offset > field.offset ||
                field.count_binding->storage_size > field.offset - field.count_binding->offset)))
        return "invalid inline array descriptor";
    if (const char* error = binary_schema_count_value(field, nullptr, binary_data(binary) + offset, endian, count))
        return error;
    if (*count > INT64_MAX || *count > (available - field.offset) / field.stride)
        return "inline array exceeds the byte source";
    return nullptr;
}

static const char* binary_schema_span_region(const BinarySchemaField& field,
        const void* record, const void** items, uint64_t* count) {
    if (!record || !field.locate || !field.dereference || !field.extent || !field.stride)
        return "native span has no compiled count/extent binding";
    if (const char* error = binary_schema_count_value(field, record, nullptr, BINARY_SCHEMA_NATIVE, count))
        return error;
    uint64_t capacity = 0;
    if (!field.extent(record, &capacity)) return "native span capacity is negative or invalid";
    if (*count > capacity) return "native span count exceeds its admitted allocation extent";
    if (*count > INT64_MAX || *count > (uint64_t)PTRDIFF_MAX / field.stride)
        return "native span count or byte extent overflows";
    *items = field.dereference(field.locate(record));
    if (!*items && *count) return "native span pointer is null with a positive count";
    if (*items && (uintptr_t)*items > UINTPTR_MAX - *count * field.stride)
        return "native span address extent overflows";
    return nullptr;
}

static Item binary_schema_span_wrap(const BinarySchemaField* field, const void* items,
    uint64_t count, BinarySchemaOwner* owner, Item binary, size_t offset, BinarySchemaEndian endian);

bool binary_schema_little(BinarySchemaEndian endian) {
    const uint16_t probe = 1;
    return endian == BINARY_SCHEMA_NATIVE ? *(const uint8_t*)&probe != 0 : endian == BINARY_SCHEMA_LITTLE;
}

static uint64_t binary_schema_bits(const void* slot, size_t width, BinarySchemaEndian endian) {
    uint64_t bits = 0;
    bool little = binary_schema_little(endian);
    const uint8_t* bytes = (const uint8_t*)slot;
    for (size_t i = 0; i < width; i++)
        bits |= (uint64_t)bytes[little ? i : width - i - 1] << (8 * i);
    return bits;
}

static VirtualOpStatus binary_schema_scalar(BinaryFieldKind kind, size_t storage_size,
        const void* slot, BinarySchemaEndian endian, Item* out) {
    size_t width = 0;
    if (!binary_schema_scalar_width(kind, &width) || width != storage_size)
        return binary_schema_failed(out, "binary schema scalar width disagrees with its binding");
    uint64_t bits = binary_schema_bits(slot, width, endian);
    switch (kind) {
    case BINARY_FIELD_BOOL:
        if (bits > 1) return binary_schema_failed(out, "binary schema boolean is not zero or one");
        *out = {.item = b2it(bits)}; break;
    case BINARY_FIELD_I8: *out = {.item = NUM_SIZED_PACK(NUM_INT8, bits)}; break;
    case BINARY_FIELD_U8: *out = {.item = NUM_SIZED_PACK(NUM_UINT8, bits)}; break;
    case BINARY_FIELD_I16: *out = {.item = NUM_SIZED_PACK(NUM_INT16, bits)}; break;
    case BINARY_FIELD_U16: *out = {.item = NUM_SIZED_PACK(NUM_UINT16, bits)}; break;
    case BINARY_FIELD_I32: *out = {.item = NUM_SIZED_PACK(NUM_INT32, bits)}; break;
    case BINARY_FIELD_U32: *out = {.item = NUM_SIZED_PACK(NUM_UINT32, bits)}; break;
    case BINARY_FIELD_I64: *out = box_int64_value((int64_t)bits); break;
    case BINARY_FIELD_U64: *out = box_uint64_value(bits); break;
    case BINARY_FIELD_F32: *out = {.item = NUM_SIZED_PACK(NUM_FLOAT32, bits)}; break;
    case BINARY_FIELD_F64: {
        double value;
        memcpy(&value, &bits, sizeof(value));
        *out = push_d(value); break;
    }
    default: return binary_schema_failed(out, "unsupported binary schema scalar");
    }
    return get_type_id(*out) == LMD_TYPE_ERROR ? VIRTUAL_OP_ERROR : VIRTUAL_OP_OK;
}

static VirtualOpStatus binary_schema_field(BinarySchemaView* view, size_t index,
                                           Item* out) {
    if (!out || !binary_schema_view_valid(view))
        return binary_schema_failed(out, "binary schema owner is no longer valid");
    if (index >= view->schema->field_count) return VIRTUAL_OP_MISSING;
    const BinarySchemaField* field = &view->schema->fields[index];
    const void* slot = nullptr;
    bool buffered = get_type_id(view->binary) == LMD_TYPE_BINARY;
    if (buffered) {
        Binary* binary = view->binary.get_binary();
        size_t length = binary_length(binary);
        if (field->locate || field->kind == BINARY_FIELD_REFERENCE ||
                field->offset > view->schema->byte_size ||
                field->storage_size > view->schema->byte_size - field->offset ||
                view->offset > length || field->offset > length - view->offset ||
                field->storage_size > length - view->offset - field->offset)
            return binary_schema_failed(out, "binary schema field exceeds its byte source");
        slot = binary_data(binary) + view->offset + field->offset;
    } else {
        if (!view->record || !field->locate)
            return binary_schema_failed(out, "native schema field has no compiled binding");
        slot = field->locate(view->record);
    }
    if (!slot) return binary_schema_failed(out, "binary schema field has no storage");
    if (binary_schema_is_span(field->kind)) {
        if (buffered) {
            uint64_t count = 0;
            Binary* bytes = view->binary.get_binary();
            if (const char* error = binary_schema_buffer_count(*field, bytes, view->offset, view->endian, &count))
                return binary_schema_failed(out, error);
            size_t offset = view->offset + field->offset;
            if (field->kind == BINARY_FIELD_BYTES) {
                if (!count) { *out = ItemNull; return VIRTUAL_OP_OK; }
                Binary* slice = heap_binary_slice(bytes, offset, count);
                if (!slice) return binary_schema_failed(out, "cannot create binary field view");
                *out = {.item = x2it(slice)};
            } else *out = binary_schema_span_wrap(field, nullptr, count, nullptr,
                view->binary, offset, view->endian);
            return item_is_error(*out) ? VIRTUAL_OP_ERROR : VIRTUAL_OP_OK;
        }
        const void* items = nullptr;
        uint64_t count = 0;
        if (const char* failure = binary_schema_span_region(*field, view->record, &items, &count))
            return binary_schema_failed(out, failure);
        if (!items && field->nullable) { *out = ItemNull; return VIRTUAL_OP_OK; }
        if (field->kind == BINARY_FIELD_BYTES) {
            if (count > UINT32_MAX || field->stride != 1)
                return binary_schema_failed(out, "native byte span exceeds binary storage limits");
            // owned bytes remain safe when the native allocation is invalidated.
            *out = heap_binary_value_from_bytes((const char*)items, (size_t)count);
            if (item_is_error(*out)) return binary_schema_failed(out, "cannot copy native byte span");
        } else *out = binary_schema_span_wrap(field, items, count, view->owner, ItemNull, 0, BINARY_SCHEMA_NATIVE);
        return get_type_id(*out) == LMD_TYPE_ERROR ? VIRTUAL_OP_ERROR : VIRTUAL_OP_OK;
    }
    if (field->kind == BINARY_FIELD_ITEM) {
        if (buffered || field->storage_size != sizeof(Item))
            return binary_schema_failed(out, "boxed native fields cannot be decoded from bytes");
        memcpy(out, slot, sizeof(Item));
        if (get_type_id(*out) == LMD_TYPE_NULL) {
            if (!field->nullable && field->logical_type && field->logical_type != &TYPE_ANY)
                return binary_schema_failed(out, "nonnull native boxed field is null");
        } else if (field->logical_type && field->logical_type != &TYPE_ANY &&
                item_semantic_type_id(get_type_id(*out)) != field->logical_type->type_id)
            return binary_schema_failed(out, "native boxed value violates its schema field type");
        return VIRTUAL_OP_OK;
    }
    if (field->kind == BINARY_FIELD_RECORD || field->kind == BINARY_FIELD_REFERENCE) {
        if (!field->target || (field->kind == BINARY_FIELD_RECORD &&
                field->storage_size < field->target->byte_size))
            return binary_schema_failed(out, "binary schema record binding is incompatible");
        const void* target = slot;
        if (field->kind == BINARY_FIELD_REFERENCE) {
            if (!field->dereference)
                return binary_schema_failed(out, "native schema reference has no typed binding");
            target = field->dereference(slot);
            if (!target) {
                if (!field->nullable)
                    return binary_schema_failed(out, "nonnull native schema reference is null");
                *out = ItemNull;
                return VIRTUAL_OP_OK;
            }
        }
        // The child retains the same owner; a live GC wrapper alone cannot pin a native arena.
        *out = binary_schema_wrap(field->target, buffered ? nullptr : target,
            view->owner, view->binary, view->offset + field->offset, view->endian);
        return get_type_id(*out) == LMD_TYPE_ERROR ? VIRTUAL_OP_ERROR : VIRTUAL_OP_OK;
    }
    return binary_schema_scalar(field->kind, field->storage_size, slot, view->endian, out);
}

static VirtualOpStatus binary_schema_get(void* data, Item key, Item* out) {
    BinarySchemaView* view = (BinarySchemaView*)data;
    if (!binary_schema_view_valid(view))
        return binary_schema_failed(out, "binary schema owner is no longer valid");
    if (!is_text_type_id(get_type_id(key))) return VIRTUAL_OP_MISSING;
    for (size_t i = 0; i < view->schema->field_count; i++) {
        const char* name = view->schema->fields[i].name;
        if (name && strlen(name) == key.get_len() &&
                memcmp(name, key.get_chars(), key.get_len()) == 0)
            return binary_schema_field(view, i, out);
    }
    return VIRTUAL_OP_MISSING;
}

static VirtualOpStatus binary_schema_tag(void* data, Item* out) {
    BinarySchemaView* view = (BinarySchemaView*)data;
    if (!binary_schema_view_valid(view))
        return binary_schema_failed(out, "binary schema owner is no longer valid");
    *out = {.item = s2it(heap_create_name(view->schema->tag, strlen(view->schema->tag)))};
    return VIRTUAL_OP_OK;
}

static int64_t binary_schema_count(void* data) {
    BinarySchemaView* view = (BinarySchemaView*)data;
    return binary_schema_view_valid(view) ? view->schema->field_count : 0;
}

static VirtualOpStatus binary_schema_key_at(void* data, int64_t index, Item* out) {
    BinarySchemaView* view = (BinarySchemaView*)data;
    if (!binary_schema_view_valid(view))
        return binary_schema_failed(out, "binary schema owner is no longer valid");
    if (index < 0 || (uint64_t)index >= view->schema->field_count) return VIRTUAL_OP_MISSING;
    const char* name = view->schema->fields[index].name;
    *out = {.item = s2it(heap_create_name(name, strlen(name)))};
    return VIRTUAL_OP_OK;
}

static VirtualOpStatus binary_schema_value_at(void* data, int64_t index, Item* out) {
    if (!binary_schema_view_valid((BinarySchemaView*)data))
        return binary_schema_failed(out, "binary schema owner is no longer valid");
    if (index < 0) return VIRTUAL_OP_MISSING;
    return binary_schema_field((BinarySchemaView*)data, (size_t)index, out);
}

static VirtualOpStatus binary_schema_prepare(void* data, Item* error) {
    return binary_schema_view_valid((BinarySchemaView*)data) ? VIRTUAL_OP_OK :
        binary_schema_failed(error, "binary schema owner is no longer valid");
}

static int64_t binary_schema_no_children(void*) { return 0; }
static VirtualOpStatus binary_schema_no_child(void* data, int64_t, Item* out) {
    return binary_schema_prepare(data, out) == VIRTUAL_OP_ERROR ? VIRTUAL_OP_ERROR : VIRTUAL_OP_MISSING;
}
static VirtualOpStatus binary_schema_namespace(void* data, Item* out) {
    if (binary_schema_prepare(data, out) == VIRTUAL_OP_ERROR) return VIRTUAL_OP_ERROR;
    *out = ItemNull;
    return VIRTUAL_OP_OK;
}
static VirtualOpStatus binary_schema_readonly_field(void* data, Item, Item, Item* out) {
    return binary_schema_prepare(data, out) == VIRTUAL_OP_ERROR ? VIRTUAL_OP_ERROR : VIRTUAL_OP_READONLY;
}
static VirtualOpStatus binary_schema_readonly_child(void* data, int64_t, Item, Item* out) {
    return binary_schema_prepare(data, out) == VIRTUAL_OP_ERROR ? VIRTUAL_OP_ERROR : VIRTUAL_OP_READONLY;
}

static const VelmtVtable binary_schema_vtable = {
    {LAMBDA_VIRTUAL_ABI_VERSION, LMD_TYPE_VELMT, {0, 0, 0},
        binary_schema_destroy, binary_schema_trace, binary_schema_version},
    {binary_schema_tag, binary_schema_namespace,
        {binary_schema_get, binary_schema_readonly_field, nullptr, nullptr, binary_schema_count,
         binary_schema_key_at, binary_schema_value_at},
        {binary_schema_no_children, binary_schema_no_child, binary_schema_readonly_child, nullptr,
         binary_schema_prepare}}
};

template<class Walk, class Construct>
static Item binary_schema_publish(Walk& walk, Construct& construct) {
    size_t item_count = 0;
    auto count = [&item_count](Item) {
        if (item_count == SIZE_MAX / sizeof(Item)) return false;
        item_count++;
        return true;
    };
    if (!walk(count)) return binary_schema_error("native binary schema graph exceeds supported root extent");
    // retain native Item edges before allocating either virtual carrier.
    RootSpan native_items(item_count);
    if (item_count && !native_items.valid()) return binary_schema_error("cannot root native schema Items");
    size_t item_index = 0;
    auto retain = [&native_items, &item_index](Item item) {
        native_items.words()[item_index++] = item.item;
        return true;
    };
    if (item_count && !walk(retain)) return binary_schema_error("cannot retain native schema Items");
    return construct();
}

static bool binary_schema_span_valid(const BinarySchemaSpan* span) {
    return span && (span->owner ? span->owner->valid && span->generation == span->owner->generation
                                : get_type_id(span->binary) == LMD_TYPE_BINARY);
}

template<class Visitor>
static bool binary_schema_visit_span(const BinarySchemaSpan* span, Visitor& visit) {
    if (!span->owner) return visit(span->binary);
    if (span->field->element_kind != BINARY_FIELD_RECORD) return true;
    for (uint64_t i = 0; i < span->count; i++) {
        if (!binary_schema_visit_items(span->field->target,
                (const uint8_t*)span->items + i * span->field->stride, visit, 0)) return false;
    }
    return true;
}

static void binary_schema_span_destroy(void* data) {
    BinarySchemaSpan* span = (BinarySchemaSpan*)data;
    binary_schema_owner_release(span->owner);
    mem_free(span);
}
static void binary_schema_span_trace(void* data, gc_heap* gc) {
    BinarySchemaSpan* span = (BinarySchemaSpan*)data;
    auto mark = [gc](Item item) { gc_mark_item(gc, item.item); return true; };
    if (binary_schema_span_valid(span)) binary_schema_visit_span(span, mark);
}
static uint64_t binary_schema_span_version(void* data) {
    BinarySchemaSpan* span = (BinarySchemaSpan*)data;
    return span->owner ? span->owner->generation : 0;
}
static VirtualOpStatus binary_schema_span_prepare(void* data, Item* error) {
    return binary_schema_span_valid((BinarySchemaSpan*)data) ? VIRTUAL_OP_OK :
        binary_schema_failed(error, "native schema span owner is no longer valid");
}
static int64_t binary_schema_span_count(void* data) {
    BinarySchemaSpan* span = (BinarySchemaSpan*)data;
    return binary_schema_span_valid(span) ? (int64_t)span->count : 0;
}
static VirtualOpStatus binary_schema_span_get(void* data, int64_t index, Item* out) {
    if (binary_schema_span_prepare(data, out) == VIRTUAL_OP_ERROR) return VIRTUAL_OP_ERROR;
    BinarySchemaSpan* span = (BinarySchemaSpan*)data;
    if (index < 0 || (uint64_t)index >= span->count) return VIRTUAL_OP_MISSING;
    const BinarySchemaField* field = span->field;
    size_t offset = span->offset + (size_t)index * field->stride;
    const uint8_t* base = span->owner ? (const uint8_t*)span->items : binary_data(span->binary.get_binary());
    const void* slot = base + offset;
    if (field->element_kind == BINARY_FIELD_RECORD) {
        *out = binary_schema_wrap(field->target, span->owner ? slot : nullptr, span->owner,
            span->binary, span->owner ? 0 : offset, span->endian);
        return get_type_id(*out) == LMD_TYPE_ERROR ? VIRTUAL_OP_ERROR : VIRTUAL_OP_OK;
    }
    return binary_schema_scalar(field->element_kind, field->stride, slot, span->endian, out);
}
static VirtualOpStatus binary_schema_span_set(void* data, int64_t, Item, Item* out) {
    return binary_schema_span_prepare(data, out) == VIRTUAL_OP_ERROR ? VIRTUAL_OP_ERROR : VIRTUAL_OP_READONLY;
}
static VirtualOpStatus binary_schema_span_splice(void* data, int64_t, int64_t,
        const Item*, int64_t, Item* out) {
    return binary_schema_span_prepare(data, out) == VIRTUAL_OP_ERROR ? VIRTUAL_OP_ERROR : VIRTUAL_OP_READONLY;
}
static const VArrayVtable binary_schema_span_vtable = {
    {LAMBDA_VIRTUAL_ABI_VERSION, LMD_TYPE_VARRAY, {0, 0, 0}, binary_schema_span_destroy,
        binary_schema_span_trace, binary_schema_span_version},
    {binary_schema_span_count, binary_schema_span_get, binary_schema_span_set,
        binary_schema_span_splice, binary_schema_span_prepare}
};

static Item binary_schema_span_wrap(const BinarySchemaField* field, const void* items,
        uint64_t count, BinarySchemaOwner* owner, Item binary, size_t offset, BinarySchemaEndian endian) {
    BinarySchemaSpan source = {field, items, count, owner, owner ? owner->generation : 0, binary, offset, endian};
    auto walk = [&source](auto& visit) { return binary_schema_visit_span(&source, visit); };
    auto construct = [&source]() -> Item {
        BinarySchemaSpan* span = (BinarySchemaSpan*)mem_calloc(1, sizeof(BinarySchemaSpan), MEM_CAT_CONTAINER);
        if (!span) return binary_schema_error("cannot allocate native schema span");
        *span = source;
        if (span->owner) span->owner->references++;
        Item result = varray_new(&binary_schema_span_vtable, span, nullptr, nullptr);
        if (get_type_id(result) != LMD_TYPE_VARRAY) {
            binary_schema_span_destroy(span);
            return binary_schema_error("cannot allocate native schema array");
        }
        return result;
    };
    return binary_schema_publish(walk, construct);
}

static Item binary_schema_wrap(const BinarySchema* schema, const void* record,
        BinarySchemaOwner* owner, Item binary, size_t offset, BinarySchemaEndian parent_endian) {
    if (!schema || !schema->tag || (!schema->fields && schema->field_count))
        return binary_schema_error("invalid binary schema descriptor");
    RootFrame roots(1);
    Rooted<Item> source(roots, binary);
    auto walk = [schema, record](auto& visit) { return binary_schema_visit_items(schema, record, visit, 0); };
    auto construct = [&]() -> Item {
        BinarySchemaView* view = (BinarySchemaView*)mem_calloc(1, sizeof(BinarySchemaView), MEM_CAT_CONTAINER);
        if (!view) return binary_schema_error("cannot allocate binary schema view");
        *view = {schema, record, owner, owner ? owner->generation : 0, source.get(), offset,
            schema->endian == BINARY_SCHEMA_INHERIT ? parent_endian : schema->endian};
        if (owner) owner->references++;
        Item result = velmt_new(&binary_schema_vtable, view, nullptr, nullptr);
        if (get_type_id(result) != LMD_TYPE_VELMT) {
            binary_schema_destroy(view);
            return binary_schema_error("cannot allocate binary schema carrier");
        }
        return result;
    };
    return binary_schema_publish(walk, construct);
}

Item binary_schema_native_view(const BinarySchema* schema, const void* record,
                              BinarySchemaOwner* owner) {
    if (!record || !owner || !owner->valid)
        return binary_schema_error("native schema view needs a live owner and record");
    return binary_schema_wrap(schema, record, owner, ItemNull, 0);
}

// Constant fields are part of admission, including fixed-size nested records.
static bool binary_constants_match(const BinarySchema* schema, Binary* bytes, size_t offset,
        BinarySchemaEndian parent, unsigned depth) {
    if (depth > 128) return false;
    BinarySchemaEndian order = schema->endian == BINARY_SCHEMA_INHERIT ? parent : schema->endian;
    for (size_t i = 0; i < schema->field_count; ++i) {
        const auto& f = schema->fields[i];
        const uint8_t* p = binary_data(bytes) + offset + f.offset;
        if (f.constant_bytes) {
            if (memcmp(p, binary_data(f.constant_bytes), f.storage_size)) return false;
        } else if (f.has_constant && binary_schema_bits(p, f.storage_size, order) != f.constant_bits) return false;
        if (f.target && f.target->checks_constants) {
            uint64_t n = 1;
            if (f.kind == BINARY_FIELD_SPAN && binary_schema_buffer_count(f, bytes, offset, order, &n)) return false;
            for (size_t j = 0; j < n; ++j)
                if (!binary_constants_match(f.target, bytes, offset + f.offset + j*f.stride, order, depth+1)) return false;
        }
    }
    return true;
}

static Item binary_schema_decode_at(const BinarySchema* schema, Item binary, size_t offset) {
    if (!schema || (!schema->fields && schema->field_count) || get_type_id(binary) != LMD_TYPE_BINARY ||
            offset > binary_length(binary.get_binary()) ||
            schema->byte_size > binary_length(binary.get_binary()) - offset)
        return binary_schema_error("binary schema source is truncated or not binary");
    if (schema->binding) return binary_schema_error("native schema references cannot be decoded from bytes");
    for (size_t i = 0; i < schema->field_count; i++) {
        if (schema->fields[i].locate || schema->fields[i].kind == BINARY_FIELD_REFERENCE ||
                schema->fields[i].dereference ||
                schema->fields[i].kind == BINARY_FIELD_ITEM)
            return binary_schema_error("native schema references cannot be decoded from bytes");
        if (binary_schema_is_span(schema->fields[i].kind)) {
            uint64_t count;
            BinarySchemaEndian endian = schema->endian == BINARY_SCHEMA_INHERIT ? BINARY_SCHEMA_NATIVE : schema->endian;
            if (const char* error = binary_schema_buffer_count(schema->fields[i], binary.get_binary(), offset, endian, &count))
                return binary_schema_error(error);
        }
    }
    if (schema->checks_constants && !binary_constants_match(schema, binary.get_binary(), offset, BINARY_SCHEMA_NATIVE, 0))
        return binary_schema_error("binary schema constant mismatch");
    return binary_schema_wrap(schema, nullptr, nullptr, binary, offset);
}

Item binary_schema_decode(const BinarySchema* schema, Item binary) {
    return binary_schema_decode_at(schema, binary, 0);
}

const BinarySchema* binary_schema_from_type(Type* type) {
    type = type_field_unwrap_simple_decl(type);
    return type && type->type_id == LMD_TYPE_TYPE && type->kind == TYPE_KIND_BINARY_SCHEMA
        ? &((TypeBinarySchema*)type)->layout : nullptr;
}

bool binary_schema_matches(Item value, const BinarySchema* schema) {
    if (get_type_id(value) != LMD_TYPE_VELMT || !value.velmt ||
            value.velmt->vtable != &binary_schema_vtable) return false;
    BinarySchemaView* view = (BinarySchemaView*)value.velmt->data;
    return binary_schema_view_valid(view) &&
        (view->schema == schema || view->schema->identity == schema);
}

const void* binary_schema_native_record(Item value, const char* binding) {
    if (get_type_id(value) != LMD_TYPE_VELMT || !value.velmt ||
            value.velmt->vtable != &binary_schema_vtable) return nullptr;
    BinarySchemaView* view = (BinarySchemaView*)value.velmt->data;
    return binary_schema_view_valid(view) && view->record && view->schema->binding &&
        binding && strcmp(view->schema->binding, binding) == 0 ? view->record : nullptr;
}

extern "C" Item fn_binary_decode(Item binary, Item type) {
    const BinarySchema* schema = get_type_id(type) == LMD_TYPE_TYPE
        ? binary_schema_from_type(type.type) : nullptr;
    if (!schema || schema->binding)
        return binary_schema_error("binary_decode requires a buffer schema, not a native binding");
    return binary_schema_decode(schema, binary);
}

extern "C" Item fn_binary_decode_at(Item binary, Item type, Item position) {
    int64_t offset;
    if (!lambda_item_to_int64_exact(position, &offset) || offset < 0 || (uint64_t)offset > SIZE_MAX)
        return binary_schema_error("binary_decode_at requires a nonnegative byte offset");
    return binary_schema_decode_at(get_type_id(type) == LMD_TYPE_TYPE ?
        binary_schema_from_type(type.type) : nullptr, binary, (size_t)offset);
}

// The static layer and each published view own independent storage references.
// Offsets are relative to the current Binary slice, including nested USDZ members.
Item binary_schema_numeric_view(MarkBuilder& builder, Binary* binary, size_t offset,
        ArrayNumElemType type, int rank, const int64_t* dimensions) {
    if (!binary || !dimensions || rank < 1 || rank > LAMBDA_ARRAY_NUM_MAX_NDIM ||
            (type & 15) || (unsigned)type > ELEM_UINT8_CLAMPED) return ItemNull;
    ByteSpan bytes = binary_span(binary);
    size_t width = ELEM_TYPE_SIZE[type >> 4];
    if (!width || !bytes.storage || offset > bytes.length || bytes.offset > SIZE_MAX - offset ||
            (bytes.offset + offset) % width || (uintptr_t)(binary_data(binary) + offset) % width)
        return ItemNull;
    size_t capacity = (bytes.length - offset) / width;
    size_t count = 1;
    for (int i = 0; i < rank; ++i) {
        if (dimensions[i] <= 0 || (uint64_t)dimensions[i] > capacity / count) return ItemNull;
        count *= dimensions[i];
    }
    // Reserve only the descriptor and shape in the Input arena.
    int64_t empty[LAMBDA_ARRAY_NUM_MAX_NDIM] = {};
    Item result = builder.createNumericArray(type, rank, empty);
    if (get_type_id(result) != LMD_TYPE_ARRAY_NUM) return ItemNull;
    auto array = result.array_num;
    auto shape = (ArrayNumShape*)(uintptr_t)array->extra;
    if (!array_num_init_storage_view(array, shape, bytes.storage, type, bytes.offset + offset, count, false))
        return ItemNull;
    if (!pool_add_cleanup(builder.pool(), [](void* p) { byte_storage_release((ByteStorage*)p); }, bytes.storage)) {
        byte_storage_release(bytes.storage);
        return ItemNull;
    }
    shape->ndim = rank;
    shape->is_f_contig = rank == 1;
    int64_t stride = 1;
    for (int i = rank - 1; i >= 0; --i) {
        array_num_shape_dims(shape)[i] = dimensions[i];
        array_num_shape_strides(shape)[i] = stride;
        stride *= dimensions[i];
    }
    return result;
}

Item binary_schema_adopt_numeric_view(ArrayNum* source) {
    if (!source->is_static || !source->is_view || source->is_mutable_view || !source->extra) return ItemNull;
    auto original = (ArrayNumShape*)(uintptr_t)source->extra;
    if (original->backing_kind != ARRAY_NUM_BACKING_BYTE_STORAGE || !original->is_c_contig ||
            !original->backing || original->base) return ItemNull;
    size_t size = sizeof(ArrayNumShape) + 2 * original->ndim * sizeof(int64_t);
    RootFrame roots(1);
    Rooted<ArrayNum*> view(roots, (ArrayNum*)heap_calloc(sizeof(ArrayNum), LMD_TYPE_ARRAY_NUM));
    if (!view.get()) return ItemError;
    auto shape = (ArrayNumShape*)heap_data_calloc(size);
    if (!shape) return ItemError;
    memcpy(shape, original, size);
    if (!array_num_init_derived_view(view.get(), shape, source, 0)) return ItemError;
    auto array = view.get();
    array->type_id = LMD_TYPE_ARRAY_NUM;
    array->set_elem_type(source->get_elem_type());
    array->is_view = array->is_ndim = 1;
    array->length = array->capacity = source->length;
    array->extra = (int64_t)(uintptr_t)shape;
    array->cow_state = COW_STATE_SHARED;
    return {.array_num = array};
}

Item binary_schema_read_index(Item value, const BinarySchema* schema, size_t index) {
    if (!binary_schema_matches(value, schema) || schema->binding) return ItemError;
    Item result = ItemError;
    binary_schema_field((BinarySchemaView*)value.velmt->data, index, &result);
    return result;
}

extern "C" Item fn_binary_bytes(Item value) {
    if (get_type_id(value) != LMD_TYPE_VELMT || value.velmt->vtable != &binary_schema_vtable)
        return binary_schema_error("binary_bytes expects a decoded buffer record");
    auto view = (BinarySchemaView*)value.velmt->data;
    if (!binary_schema_view_valid(view) || view->owner || get_type_id(view->binary) != LMD_TYPE_BINARY)
        return binary_schema_error("binary_bytes cannot expose native storage");
    Binary* source = view->binary.get_binary();
    size_t size = view->schema->byte_size;
    if (view->schema->field_count) {
        const auto& last = view->schema->fields[view->schema->field_count-1];
        if (last.count_binding) {
            uint64_t count;
            if (const char* error = binary_schema_buffer_count(last, source, view->offset, view->endian, &count))
                return binary_schema_error(error);
            size = last.offset + count * last.stride;
        }
    }
    if (!size) return ItemNull;
    Binary* slice = heap_binary_slice(source, view->offset, size);
    return slice ? Item{.item=x2it(slice)} : ItemError;
}
