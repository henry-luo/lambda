// D10.1.11v2. Serialize authored layer values at the export boundary only.
#include "usd_layer.hpp"
#include "lambda/input/input-scene3d.hpp"
#include "lambda/format/format.h"
#include "lib/str.h"
#include "lib/strbuf.h"

namespace {
using namespace lambda;
struct LayerWriter {
    StrBuf* out;
    const char* error=nullptr;
    size_t remaining=32000000;

    bool check(unsigned depth) {
        if (error) return false;
        if (!remaining || depth>128 || out->length>SCENE_ASSET_BUFFER_LIMIT) {
            error="USD: layer export limit exceeded"; return false;
        }
        --remaining;
        return true;
    }
    void text(const char* s) {
        if (error) return;
        if (!s || out->length>SCENE_ASSET_BUFFER_LIMIT || strlen(s)>SCENE_ASSET_BUFFER_LIMIT-out->length) {
            error="USD: missing or oversized text"; return;
        }
        strbuf_append_str(out,s);
    }
    void word(const char* s,bool type=false) {
        if (!s || !*s || strlen(s)>1024) { error="USD: missing or invalid identifier"; return; }
        for (const char* p=s;*p;++p) {
            if (type && !strcmp(p,"[]")) break;
            unsigned char c=*p;
            if (c<128 && !isalnum(c) && !strchr("_.:",c)) { error="USD: invalid identifier"; return; }
        }
        text(s);
    }
    void quote(const char* s) {
        if (!s || strlen(s)>SCENE_ASSET_BUFFER_LIMIT) { error="USD: expected bounded text"; return; }
        text("\"");
        for (;*s && !error;s++) {
            if (*s=='\n') text("\\n");
            else if (*s=='\t') text("\\t");
            else if (*s=='\r') text("\\r");
            else {
                if (*s=='"' || *s=='\\') text("\\");
                strbuf_append_char(out,*s);
            }
        }
        text("\"");
    }
    void reference(const char* s,bool path) {
        if (!s || strpbrk(s,path ? "<>\n\r" : "@\n\r")) {
            error="USD: unsupported reference delimiter"; return;
        }
        text(path ? "<" : "@"); text(s); text(path ? ">" : "@");
    }
    void value(ItemReader item,const char* type,const char* key,unsigned depth,bool tuple=false) {
        if (!check(depth)) return;
        bool target=asset_is(type,"rel") || asset_is(key,"inherits") || asset_is(key,"specializes") ||
            (key && str_iends_with_const(key,strlen(key),".connect"));
        if (item.isArray()) {
            auto items=item.asArray();
            bool list=!tuple && (!type || target || str_iends_with_const(type,strlen(type),"[]"));
            text(list ? "[" : "(");
            for (int64_t i=0;i<items.length() && !error;i++) {
                if (i) text(", ");
                value(items.get(i),type,key,depth+1,true);
            }
            text(list ? "]" : ")");
        } else if (item.isElement()) {
            auto e=item.asElement();
            if (e.hasTag("block")) text("None");
            else if (e.hasTag("dictionary")) {
                text("{\n");
                for (int64_t i=0;i<e.childCount() && !error;i++)
                    field(e.childAt(i).asElement(),depth+1,true);
                text("}");
            } else if (e.hasTag("arc")) {
                const char* src=e.get_attr("src").cstring();
                const char* dest=e.get_attr("target").cstring();
                if (src) reference(src,false);
                if (dest) reference(dest,true);
                if (!src && !dest) error="USD: empty arc";
                metadata(e,depth+1);
            } else if (e.hasTag("relocation")) {
                reference(e.get_attr("from").cstring(),true);
                text(": ");
                reference(e.get_attr("to").cstring(),true);
            } else error="USD: unsupported layer value";
        } else if (item.isMap() && asset_is(key,"variants")) {
            auto map=item.asMap();
            auto entries=map.entries();
            const char* name; ItemReader selection;
            text("{\n");
            while (!error && entries.next(&name,&selection)) {
                text("string "); word(name); text(" = "); quote(selection.cstring()); text("\n");
            }
            text("}");
        } else if (item.isString() || item.isSymbol()) {
            const char* s=item.isSymbol() ? item.asSymbol()->chars : item.cstring();
            if (target) reference(s,true);
            else if (asset_is(type,"asset") || asset_is(type,"asset[]")) reference(s,false);
            else quote(s);
        } else if (item.isBool()) text(item.asBool()?"true":"false");
        else if (item.isUInt64()) strbuf_append_uint64(out,item.asUInt64());
        else if (item.isInt()) strbuf_append_int64(out,item.asInt());
        else if (item.isFloat()) strbuf_append_format(out,"%.17g",item.asFloat());
        else error="USD: unsupported scalar";
    }
    void field(ElementReader f,unsigned depth,bool dict=false) {
        if (!check(depth)) return;
        const char* key=f.get_attr("key").cstring();
        const char* type=f.get_attr("dtype").cstring();
        for (auto attr:{"op","custom","variability"}) {
            if (const char* prefix=f.get_attr(attr).cstring()) { word(prefix); text(" "); }
        }
        if (type) { word(type,true); text(" "); }
        if (dict) quote(key); else word(key);
        ItemReader v=f.get_attr("value");
        if (!v.isNull()) {
            text(" = ");
            bool relocates=asset_is(key,"relocates");
            if (relocates) {
                text("{");
                auto pairs=v.asArray();
                for (int64_t i=0;i<pairs.length() && !error;i++) {
                    if (i) text(", ");
                    value(pairs.get(i),type,key,depth+1);
                }
                text("}");
            } else value(v,type,key,depth+1);
        }
        metadata(f,depth+1);
        text("\n");
    }
    void metadata(ElementReader node,unsigned depth) {
        if (!check(depth)) return;
        bool opened=false;
        for (int64_t i=0;i<node.childCount() && !error;i++) {
            auto child=node.childAt(i).asElement();
            if (!child.hasTag("meta")) continue;
            if (!opened) { text(" (\n"); opened=true; }
            field(child,depth+1);
        }
        if (opened) text(")");
    }
    void body(ElementReader node,unsigned depth) {
        if (!check(depth)) return;
        metadata(node,depth);
        text(depth ? " {\n" : "\n");
        const char* set=nullptr;
        for (int64_t i=0;i<node.childCount() && !error;i++) {
            auto child=node.childAt(i).asElement();
            if (child.hasTag("meta")) continue;
            bool variant=child.hasTag("variant");
            const char* next=variant ? child.get_attr("set").cstring() : nullptr;
            if (set && !asset_is(next,set)) { text("}\n"); set=nullptr; }
            if (child.hasTag("prop")) { field(child,depth+1); continue; }
            if (variant) {
                if (!set) { text("variantSet "); quote(next); text(" = {\n"); set=next; }
            } else if (child.hasTag("spec")) {
                word(child.get_attr("kind").cstring()); text(" ");
                if (const char* schema=child.get_attr("schema").cstring()) { word(schema); text(" "); }
            } else { error="USD: invalid layer member"; return; }
            quote(child.get_attr("name").cstring());
            body(child,depth+1);
        }
        if (set) text("}\n");
        if (depth) text("}\n");
    }
};
} // namespace

bool format_runtime_usd(Item root,bool package,StrBuf* out,const char** error) {
    auto node=lambda::asset_read(root).asElement();
    if (!node.hasTag("usdLayer") || node.get_attr("source").isString())
        return format_usd(root,package,out,error);
    StrBuf* source=package ? strbuf_new() : out;
    if (!source) return false;
    LayerWriter writer{source};
    writer.text("#usda 1.0\n");
    writer.body(node,0);
    bool ok=writer.check(0);
    if (error) *error=writer.error;
    if (package) {
        // Reuse the USDZ codec for alignment, ZIP limits and deterministic order.
        if (ok) {
            Pool* pool=pool_create();
            Input* input=pool ? Input::create(pool) : nullptr;
            if (input) {
                lambda::SceneAsset asset(input,"usdLayer");
                asset.attr(asset.root,"source",asset.text(source->str));
                ok=format_usd(asset.root,true,out,error);
            } else ok=false;
            if (pool) pool_destroy(pool);
        }
        strbuf_free(source);
    }
    return ok;
}
