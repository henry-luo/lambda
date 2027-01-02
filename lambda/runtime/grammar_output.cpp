// GM14 byte grammar output. Reparse and compare captures to catch greedy
// boundaries that no local token check can distinguish.
#include "../lambda.hpp"
#include "binary_schema.hpp"
#include "grammar/grammar.hpp"
#include "lambda-error.h"
#include "lambda/core/mark_reader.hpp"
#include "lambda/input/input.hpp"
#include "lib/strbuf.h"

namespace {
struct Record {
    ItemReader value;
    int64_t count() const {
        return value.isMap() ? value.asMap().size() : value.asElement().attrCount();
    }
    bool has(const char* key) const {
        return value.isMap() ? value.asMap().has(key) : value.asElement().has_attr(key);
    }
    ItemReader get(const char* key) const {
        return value.isMap() ? value.asMap().get(key) : value.asElement().get_attr(key);
    }
};
struct Emitter {
    TypeGrammar* grammar;
    StrBuf* out;
    bool checking = false;
    const char* error = nullptr;
    bool fail(const char* msg) { error=msg; return false; }
    bool bytes(const char* p,size_t n) {
        if (checking || !n) return true;
        if (n>UINT32_MAX-out->length) return fail("grammar output exceeds binary limit");
        size_t end=out->length+n;
        strbuf_append_str_n(out,p,n);
        return out->length==end || fail("grammar byte allocation failed");
    }
    static GrammarExpr* label(GrammarExpr* e) {
        if (e->kind==GX_REPEAT) e=e->items[0];
        return e->kind==GX_LABEL ? e : nullptr;
    }
    static size_t size(ItemReader x,bool present) {
        return !present ? 0 : x.isArray() ? x.asArray().length() : 1;
    }
    bool expr(GrammarExpr* e,Record src,Record parsed,int64_t& fields,unsigned depth) {
        if (depth>128) return fail("grammar output nesting limit");
        if (e->kind==GX_SEQ) {
            for (uint32_t i=0;i<e->item_count;++i)
                if (!expr(e->items[i],src,parsed,fields,depth+1)) return false;
            return true;
        }
        if (e->kind==GX_LITERAL) return bytes(e->text->chars,e->text->len);
        if (e->kind==GX_CHOICE) {
            GrammarExpr* chosen=nullptr;
            for (uint32_t i=0;i<e->item_count;++i) {
                auto option=e->items[i];
                auto tag=label(option);
                if (!tag) return fail("each output alternative requires a label");
                if (src.has(tag->text->chars)) {
                    if (chosen) return fail("ambiguous grammar alternative");
                    chosen=option;
                }
            }
            return chosen ? expr(chosen,src,parsed,fields,depth+1) : fail("no selected grammar alternative");
        }
        auto field=label(e);
        if (!field) return fail("grammar output requires labeled tokens or subrules");
        auto body=field->items[0];
        auto repeat=e->kind==GX_REPEAT ? e : body->kind==GX_REPEAT ? body : nullptr;
        if (body->kind==GX_REPEAT) body=body->items[0];
        if (body->kind!=GX_RULE) return fail("expected a labeled grammar rule");
        const char* key=field->text->chars;
        bool present=src.has(key);
        if (present) ++fields;
        auto v=src.get(key);
        auto actual=parsed.get(key);
        size_t n=size(v,present);
        if (repeat ? (n<repeat->min || (repeat->max && n>repeat->max)) : (n!=1 || v.isArray()))
            return fail("grammar repetition count mismatch");
        if (checking && size(actual,parsed.has(key))!=n) return fail("grammar capture count changed");
        auto child=grammar->rules[body->rule_index];
        if (child->hidden) return fail("hidden grammar output is ambiguous");
        for (size_t i=0;i<n;++i) {
            auto item=v.isArray() ? v.asArray().get(i) : v;
            auto decoded=actual.isArray() ? actual.asArray().get(i) : actual;
            if (!child->is_token) {
                if (!rule(child,{item},{decoded},depth+1)) return false;
            } else {
                bool symbol=child->pattern && child->pattern->is_symbol;
                Item x=item.item();
                if (symbol && item.isSymbol()) {
                    if (!bytes(x.get_chars(),x.get_len())) return false;
                } else if (!symbol && get_type_id(x)==LMD_TYPE_BINARY) {
                    Binary* b=x.get_binary();
                    if (!bytes((const char*)binary_data(b),binary_length(b))) return false;
                } else if (symbol || !item.isNull() || !child->nullable) return fail("invalid grammar token type");
                if (checking && fn_eq(x,decoded.item())!=BOOL_TRUE) return fail("grammar token boundary changed");
            }
        }
        return true;
    }
    bool rule(GrammarRule* r,Record src,Record parsed,unsigned depth) {
        if (!r || !r->body || r->hidden || r->left_recursive || depth>128)
            return fail("unsupported byte grammar output rule");
        if (!src.value.isMap() && (!src.value.isElement() || !src.value.asElement().hasTag(r->name->chars)))
            return fail("grammar record tag mismatch");
        if (checking && !parsed.value.asElement().hasTag(r->name->chars)) return fail("grammar subrule mismatch");
        int64_t fields=0;
        if (!expr(r->body,src,parsed,fields,depth+1)) return false;
        if (fields!=src.count()) return fail("unconsumed or repeated grammar attribute");
        if (checking && src.value.isElement()) {
            auto a=src.value.asElement(), b=parsed.value.asElement();
            if (a.childCount() && a.childCount()!=b.childCount()) return fail("grammar literal count changed");
            for (int64_t i=0;i<a.childCount();++i)
                if (fn_eq(a.childAt(i).item(),b.childAt(i).item())!=BOOL_TRUE) return fail("grammar literal changed");
        }
        return true;
    }
};
} // namespace

Item binary_grammar_encode(Item record,Item type) {
    RootFrame roots(3);
    Rooted<Item> source(roots,record),schema(roots,type),parsed(roots,ItemNull);
    auto target=lambda_type_grammar_rule(schema.get().type);
    auto grammar=target ? target->grammar : lambda_type_grammar(schema.get().type);
    uint32_t entry=target ? target->index : grammar->entry_rule;
    Emitter writer{grammar,strbuf_new()};
    if (!writer.out) return ItemError;
    Item result=ItemError;
    if (grammar->space_rule!=GRAMMAR_NO_RULE) writer.fail("implicit whitespace has no unique byte encoding");
    else if (writer.rule(grammar->rules[entry],{ItemReader(source.get().to_const())},{},0)) {
        Pool* pool=pool_create();
        Input* input=pool ? Input::create(pool) : nullptr;
        if (input && grammar_parse(grammar,entry,input,writer.out->str ? writer.out->str : "",
                writer.out->length,false,true,true)) {
            parsed.set(input->root);
            writer.checking=true;
            if (writer.rule(grammar->rules[entry],{ItemReader(source.get().to_const())},
                    {ItemReader(parsed.get().to_const())},0))
                result=writer.out->length ? heap_binary_value_from_bytes(writer.out->str,writer.out->length) : ItemNull;
        } else writer.fail("emitted bytes do not match the grammar");
        if (pool) pool_destroy(pool);
    }
    strbuf_free(writer.out);
    return writer.error ? err2it_or_error(err_create_heap(ERR_FORMAT_ERROR,writer.error,nullptr)) : result;
}
