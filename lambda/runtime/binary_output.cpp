// Physical records and section assembly share the same checked write traversal.
#include "binary_schema.hpp"
#include "../lambda.hpp"
#include "lambda-number-runtime.hpp"
#include "lambda-error.h"
#include "heap_api.h"
#include "gc/gc_heap.h"
#include "lambda/core/binary.h"
#include "lambda/core/mark_reader.hpp"
#include "lib/strbuf.h"
#include "lib/str.h"
#include "lib/mem.h"
#include "lib/hashmap.h"
#include <math.h>

bool binary_schema_scalar_bits(BinaryFieldKind kind, Item value, uint64_t* bits) {
    size_t width;
    if (!binary_schema_scalar_width(kind, &width)) return false;
    if (kind == BINARY_FIELD_BOOL) {
        if (get_type_id(value) != LMD_TYPE_BOOL) return false;
        *bits = value.bool_val == BOOL_TRUE;
        return true;
    }
    if (kind == BINARY_FIELD_F32 || kind == BINARY_FIELD_F64) {
        double d;
        if (!item_try_to_double(value, &d)) return false;
        if (isnan(d)) *bits = width == 4 ? 0x7fc00000 : UINT64_C(0x7ff8000000000000);
        else if (width == 4) {
            // Avoid rounding a 64-bit integer twice through a double.
            LambdaNumericRuntimePart part;
            float f = (float)d;
            if (lambda_numeric_runtime_part(value,&part)) {
                if (part.kind==LAMBDA_NUM_PART_SIGNED) f=(float)part.signed_value;
                if (part.kind==LAMBDA_NUM_PART_UNSIGNED) f=(float)part.unsigned_value;
            }
            if (isfinite(d) && !isfinite(f)) return false;
            uint32_t word;
            memcpy(&word, &f, 4);
            *bits = word;
        } else memcpy(bits, &d, 8);
        return true;
    }
    if (kind == BINARY_FIELD_U64 && get_type_id(value) == LMD_TYPE_UINT64) {
        *bits = value.get_uint64();
        return true;
    }
    int64_t n;
    if (!lambda_item_to_int64_exact(value, &n)) return false;
    uint64_t mask = UINT64_MAX >> (64 - width*8);
    if (kind == BINARY_FIELD_I8 || kind == BINARY_FIELD_I16 ||
            kind == BINARY_FIELD_I32 || kind == BINARY_FIELD_I64) {
        int64_t limit = (int64_t)(mask >> 1);
        if (n < -limit-1 || n > limit) return false;
    } else if (n < 0 || (uint64_t)n > mask) return false;
    *bits = (uint64_t)n & mask;
    return true;
}

namespace {
struct Part {
    const char* id;
    const BinarySchema* schema;
    Item value;
    size_t start, size;

    static const char* name(ItemReader r) {
        if (!r.isString() && !r.isSymbol()) return nullptr;
        auto p=r.item().get_chars();
        return p && *p && strlen(p)==r.item().get_len() ? p : nullptr;
    }
    static uint64_t hash(const void* entry,uint64_t a,uint64_t b) {
        auto id=(*(const Part* const*)entry)->id;
        return hashmap_sip(id,strlen(id),a,b);
    }
    static int compare(const void* a,const void* b,void*) {
        return strcmp((*(const Part* const*)a)->id,(*(const Part* const*)b)->id);
    }
};

const BinarySchema* layout(Item type) {
    return get_type_id(type) == LMD_TYPE_TYPE ? binary_schema_from_type(type.type) : nullptr;
}

struct Encoder {
    Part* parts = nullptr;
    struct hashmap* names = nullptr;
    int64_t count = 0;
    uint8_t* out = nullptr;
    size_t total = 0;
    bool placing = false;
    StrBuf* path = strbuf_new();
    const char* reason = nullptr;
    size_t at = 0;

    ~Encoder() {
        strbuf_free(path);
        if (names) hashmap_free(names);
        if (parts) mem_free(parts);
    }
    bool fail(const char* message) { reason = message; return false; }
    Item error() {
        strbuf_append_format(path, " at byte %zu: %s", at, reason ? reason : "invalid binary layout");
        return err2it_or_error(err_create_heap(ERR_FORMAT_ERROR, path->str, nullptr));
    }
    void trim(size_t n) { path->length = n; path->str[n] = 0; }
    bool reference(Item& value, BinaryFieldKind kind) {
        auto node = ItemReader(value.to_const()).asElement();
        bool size = node.hasTag("size");
        const char* id = Part::name(node.get_attr("target"));
        if (!parts || (!size && !node.hasTag("offset")) || !id || node.attrCount()!=1 ||
                node.childCount() || kind < BINARY_FIELD_I8 || kind > BINARY_FIELD_U64)
            return fail("expected a fixed-width integer reference");
        // A placeholder has a known width even when its target follows it.
        if (placing) { value = {.item=i2it(0)}; return true; }
        Part key{};
        key.id=id;
        Part* lookup=&key;
        auto found=(const Part* const*)hashmap_get(names,&lookup);
        if (!found) return fail("missing assembly target");
        value = {.item=i2it((int64_t)(size ? (*found)->size : (*found)->start))};
        return true;
    }
    bool scalar(Item value, BinaryFieldKind kind, size_t width, BinarySchemaEndian endian,
            size_t offset, const BinarySchemaField* field=nullptr, bool omitted=false) {
        at = offset;
        uint64_t bits = 0;
        if (omitted) bits = field->constant_bits;
        else {
            if (get_type_id(value)==LMD_TYPE_ELEMENT && !reference(value,kind)) return false;
            if (!binary_schema_scalar_bits(kind,value,&bits)) return fail("scalar type or range mismatch");
            if (field && field->has_constant && bits != field->constant_bits) return fail("constant mismatch");
        }
        if (out) {
            if (offset>total || width>total-offset) return fail("scalar exceeds output");
            bool little = binary_schema_little(endian);
            for (size_t i=0;i<width;++i) out[offset+(little ? i : width-i-1)] = (uint8_t)(bits>>(8*i));
        }
        return true;
    }
    bool lookup(Item value, const BinarySchema* schema, const BinarySchemaField& field, Item* result) {
        ItemReader source(value.to_const());
        if (source.isMap()) {
            auto map = source.asMap();
            if (!map.has(field.name)) return false;
            *result = map.get(field.name).item();
        } else if (source.isElement()) {
            auto elem = source.asElement();
            if (!elem.has_attr(field.name)) return false;
            *result = elem.get_attr(field.name).item();
        } else *result = binary_schema_read_index(value,schema,&field-schema->fields);
        return true;
    }
    bool length(Item item, const BinarySchemaField& f, size_t& n) {
        TypeId t = get_type_id(item);
        if (f.kind==BINARY_FIELD_BYTES) {
            if (t!=LMD_TYPE_NULL && t!=LMD_TYPE_BINARY) return fail("expected binary bytes");
            n = t==LMD_TYPE_NULL ? 0 : binary_length(item.get_binary());
        } else {
            if (t!=LMD_TYPE_ARRAY && t!=LMD_TYPE_ARRAY_NUM && t!=LMD_TYPE_VARRAY)
                return fail("expected array");
            if (t==LMD_TYPE_ARRAY_NUM && array_num_rank(item.array_num)!=1) return fail("expected rank-one array");
            int64_t len = fn_len(item);
            if (len<0) return fail("invalid array length");
            n = (size_t)len;
        }
        return true;
    }
    bool record(Item value, const BinarySchema* schema, BinarySchemaEndian parent,
            size_t base, size_t& size, unsigned depth=0) {
        at = base;
        if (!schema || schema->binding || depth>128 || schema->byte_size>UINT32_MAX-base)
            return fail("expected a bounded buffer schema");
        size = schema->byte_size;
        BinarySchemaEndian order = schema->endian==BINARY_SCHEMA_INHERIT ? parent : schema->endian;
        ItemReader src(value.to_const());
        size_t remaining;
        if (src.isMap()) remaining = src.asMap().size();
        else if (src.isElement() && !src.asElement().childCount()) remaining = src.asElement().attrCount();
        else if (binary_schema_matches(value,schema)) remaining = schema->field_count;
        else return fail("expected map, childless element or matching buffer record");
        size_t saved = path->length;
        if (!depth) strbuf_append_str(path,schema->tag);
        RootFrame roots(3);
        Rooted<Item> item(roots,ItemNull), other(roots,ItemNull), lane(roots,ItemNull);
        for (size_t i=0;i<schema->field_count;++i) {
            const auto& f = schema->fields[i];
            size_t mark = path->length;
            strbuf_append_char(path,'.');
            strbuf_append_str(path,f.name);
            at = base+f.offset;
            if (f.locate || f.dereference || f.offset>size || f.storage_size>size-f.offset)
                return fail("invalid field layout");
            for (size_t j=0;j<i && f.storage_size;++j) {
                const auto& g = schema->fields[j];
                if (g.storage_size && g.offset < f.offset+f.storage_size && f.offset < g.offset+g.storage_size)
                    return fail("overlapping fields");
            }
            Item raw = ItemNull;
            bool present = lookup(value,schema,f,&raw);
            item.set(raw);
            if (present) {
                if (!remaining || item_is_error(raw)) return fail("invalid field value");
                --remaining;
            } else if (!f.has_constant && !f.derive_from) return fail("missing field");
            if (f.derive_from) {
                size_t n;
                if (!lookup(value,schema,*f.derive_from,&raw)) return fail("missing counted array");
                other.set(raw);
                if (!length(raw,*f.derive_from,n)) return false;
                if (!present) item.set(Item{.item=i2it((int64_t)n)});
            }
            if (f.kind==BINARY_FIELD_RECORD) {
                size_t nested;
                if (!record(item.get(),f.target,order,base+f.offset,nested,depth+1)) return false;
            } else if (f.kind==BINARY_FIELD_SPAN || f.kind==BINARY_FIELD_BYTES) {
                size_t n = f.fixed_count;
                if (present && !length(item.get(),f,n)) return false;
                if (!f.stride || n>(UINT32_MAX-base-f.offset)/f.stride) return fail("array extent overflow");
                if (f.has_fixed_count) {
                    if (n!=f.fixed_count) return fail("fixed length mismatch");
                } else {
                    if (!f.count_binding || i+1!=schema->field_count) return fail("invalid count binding");
                    const auto& c=*f.count_binding;
                    if (lookup(value,schema,c,&raw)) {
                        other.set(raw);
                        int64_t expected;
                        if (!lambda_item_to_int64_exact(raw,&expected) || expected<0 || (size_t)expected!=n)
                            return fail("declared count disagrees with array length");
                    } else if (!c.derive_from && (!c.has_constant || c.constant_bits!=n))
                        return fail("missing or inconsistent count");
                    size = f.offset+n*f.stride;
                }
                if (f.kind==BINARY_FIELD_BYTES) {
                    const Binary* b = present ? (n ? item.get().get_binary() : nullptr) : f.constant_bytes;
                    if (n && f.constant_bytes && memcmp(binary_data(b),binary_data(f.constant_bytes),n))
                        return fail("byte constant mismatch");
                    if (n && out) {
                        if (at>total || n>total-at) return fail("bytes exceed output");
                        memcpy(out+at,binary_data(b),n);
                    }
                } else {
                    size_t prefix = path->length;
                    auto array = ArrayReader::fromItem(item.get());
                    for (size_t j=0;j<n;++j) {
                        lane.set(get_type_id(item.get())==LMD_TYPE_VARRAY ?
                            fn_index(item.get(),Item{.item=i2it((int64_t)j)}) : array.get(j).item());
                        size_t pos = base+f.offset+j*f.stride;
                        if (f.element_kind==BINARY_FIELD_RECORD) {
                            strbuf_append_format(path,"[%zu]",j);
                            size_t nested;
                            if (!record(lane.get(),f.target,order,pos,nested,depth+1)) return false;
                            trim(prefix);
                        } else if (!scalar(lane.get(),f.element_kind,f.stride,order,pos)) {
                            strbuf_append_format(path,"[%zu]",j);
                            return false;
                        }
                    }
                }
            } else if (!scalar(item.get(),f.kind,f.storage_size,order,at,&f,!present && f.has_constant)) return false;
            trim(mark);
        }
        if (remaining) return fail("unconsumed field");
        trim(saved);
        return true;
    }
    bool place(Item input) {
        auto rows=ArrayReader::fromItem(input);
        count=rows.length();
        if (!ItemReader(input.to_const()).isArray() || count>65536) return fail("expected bounded part array");
        if (!count) return true;
        parts=(Part*)mem_calloc(count,sizeof(Part),MEM_CAT_CONTAINER);
        names=hashmap_new(sizeof(Part*),count,0,0,Part::hash,Part::compare,nullptr,nullptr);
        if (!parts || !names) return fail("cannot allocate section descriptors");
        placing=true;
        for (int64_t i=0;i<count;++i) {
            auto node=rows.get(i).asElement();
            auto& part=parts[i];
            part.id=Part::name(node.get_attr("id"));
            if (!part.id || !*part.id || node.childCount() || !node.has_attr("value"))
                return fail("invalid assembly part");
            Part* entry=&part;
            if (hashmap_set(names,&entry)) return fail("duplicate part ID");
            if (hashmap_oom(names)) return fail("cannot index assembly parts");
            if (node.attrCount()!=2+node.hasTag("record")+node.has_attr("align"))
                return fail("unexpected assembly attributes");
            int64_t align=1;
            if (node.has_attr("align") && (!lambda_item_to_int64_exact(node.get_attr("align").item(),&align)
                    || align<=0 || align>UINT32_MAX || (align&(align-1)))) return fail("invalid alignment");
            if ((size_t)align-1>UINT32_MAX-total) return fail("alignment overflow");
            part.start=(total+align-1)&~(size_t)(align-1);
            part.value=node.get_attr("value").item();
            if (node.hasTag("record")) {
                part.schema=layout(node.get_attr("schema").item());
                if (!record(part.value,part.schema,BINARY_SCHEMA_NATIVE,part.start,part.size)) return false;
            } else if (node.hasTag("bytes")) {
                if (get_type_id(part.value)==LMD_TYPE_BINARY) part.size=binary_length(part.value.get_binary());
                else if (get_type_id(part.value)!=LMD_TYPE_NULL) return fail("expected raw bytes");
            } else return fail("unknown assembly instruction");
            if (part.size>UINT32_MAX-part.start) return fail("assembly exceeds binary size limit");
            total=part.start+part.size;
        }
        placing=false;
        return true;
    }
    bool assemble() {
        for (int64_t i=0;i<count;++i) {
            auto& p=parts[i];
            if (p.schema) {
                size_t size;
                if (!record(p.value,p.schema,BINARY_SCHEMA_NATIVE,p.start,size) || size!=p.size) return false;
            } else if (out && p.size) memcpy(out+p.start,binary_data(p.value.get_binary()),p.size);
        }
        return true;
    }
    Item run(Item value,Item type,bool measure,bool assembly) {
        RootFrame roots(2);
        Rooted<Item> source(roots,value), schema(roots,type);
        if (assembly) {
            if (!place(source.get()) || !assemble()) return error();
        } else if (!record(source.get(),layout(schema.get()),BINARY_SCHEMA_NATIVE,0,total)) return error();
        if (measure) return {.item=i2it((int64_t)total)};
        if (!total) return ItemNull;
        heap_gc_external_preflight(total,GC_EXTERNAL_KIND_BINARY);
        ByteStorage* storage=byte_storage_alloc(total,MEM_CAT_CONTAINER);
        if (!storage) return ItemError;
        out=storage->data;
        memset(out,0,total);
        size_t written=0;
        bool ok=assembly ? assemble() :
            (record(source.get(),layout(schema.get()),BINARY_SCHEMA_NATIVE,0,written) && written==total);
        Binary* result=ok ? heap_binary_from_storage(storage,0,total,str_is_ascii((const char*)out,total)) : nullptr;
        byte_storage_release(storage);
        if (!ok) return error();
        return result ? Item{.item=x2it(result)} : ItemError;
    }
};
} // namespace

extern "C" Item fn_binary_encode(Item value,Item type) {
    if (get_type_id(type)==LMD_TYPE_TYPE && (lambda_type_grammar(type.type) || lambda_type_grammar_rule(type.type)))
        return binary_grammar_encode(value,type);
    return Encoder{}.run(value,type,false,false);
}
extern "C" Item fn_binary_size(Item value,Item type) {
    return Encoder{}.run(value,type,true,false);
}
extern "C" Item fn_binary_assemble(Item parts) {
    return Encoder{}.run(parts,ItemNull,false,true);
}
