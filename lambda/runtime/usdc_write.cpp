// Static Crate value and structural tables. The outer layout is owned by
// lambda.scene.usdc and uses the same binary schemas as the reader.
#include "usdc_wire.hpp"
#include "binary_schema.hpp"
#include "../lambda.hpp"
#include "lambda-error.h"
#include "lambda-number-runtime.hpp"
#include "lambda/input/input-scene3d.hpp"
#include "lib/hashmap.h"
#include "lib/str.h"
#include "lib/strbuf.h"

namespace {
using namespace usdc;
using namespace lambda;
using lam::ArrayList;

// Append little-endian values explicitly, including unaligned array headers.
struct Buffer {
    StrBuf* b=strbuf_new();
    bool bad=!b;
    Buffer()=default;
    Buffer(const Buffer&)=delete;
    ~Buffer() { if (b) strbuf_free(b); }
    size_t size() const { return b ? b->length : 0; }
    const char* data() const { return b ? b->str : nullptr; }
    void put(const void* p,size_t n) {
        if (bad || !n) return;
        if (!p || n>SCENE_ASSET_BUFFER_LIMIT-size()) { bad=true; return; }
        size_t end=size()+n;
        strbuf_append_str_n(b,(const char*)p,n);
        if (size()!=end) bad=true;
    }
    void word(uint64_t v,unsigned width=8) {
        uint8_t bytes[8];
        for (unsigned i=0;i<width;i++) bytes[i]=(uint8_t)(v>>(8*i));
        put(bytes,width);
    }
    void real(double d) {
        uint64_t bits;
        memcpy(&bits,&d,8);
        word(bits);
    }
    void extra(size_t len) {
        if (len<15) return;
        for (len-=15;len>=255 && !bad;len-=255) word(255,1);
        word(len,1);
    }
    // TfFastCompression single block. A match needs a 16-bit distance and
    // the last five bytes of an LZ4 block must remain literals.
    void compressed(const Buffer& src) {
        if (src.bad) { bad=true; return; }
        Buffer block;
        block.word(0,1);
        size_t n=src.size(), anchor=0, pos=0;
        uint32_t table[4096]={};
        auto bytes=src.data();
        while (pos+12<=n && !block.bad) {
            uint32_t key=0;
            for (int k=0;k<4;k++) key=(key<<8)|(uint8_t)bytes[pos+k];
            unsigned h=(key*2654435761u)>>20;
            size_t from=table[h];
            table[h]=pos;
            if (pos==from || pos-from>65535 || memcmp(bytes+from,bytes+pos,4)) { ++pos; continue; }
            size_t end=pos+4;
            while (end<n-5 && bytes[from+end-pos]==bytes[end]) ++end;
            size_t literal=pos-anchor, run=end-pos-4;
            block.word(((literal<15 ? literal : 15)<<4)|(run<15 ? run : 15),1);
            block.extra(literal);
            block.put(bytes+anchor,literal);
            block.word(pos-from,2);
            block.extra(run);
            anchor=pos=end;
        }
        size_t tail=n-anchor;
        block.word((tail<15 ? tail : 15)<<4,1);
        block.extra(tail);
        if (tail) block.put(bytes+anchor,tail);
        if (block.bad) bad=true;
        word(block.size());
        put(block.data(),block.size());
    }
    void integers(const ArrayList<uint32_t>& v) {
        // The common delta is zero. Each remaining delta uses its smallest
        // signed lane, with the two-bit selectors preceding all lane bytes.
        Buffer encoded;
        encoded.word(0,4);
        for (size_t i=0;i<v.size();i+=4) encoded.word(0,1);
        uint32_t prev=0;
        for (size_t i=0;i<v.size() && !encoded.bad;i++) {
            int32_t d=(int32_t)(v[i]-prev);
            prev=v[i];
            if (!d) continue;
            unsigned code=d==(int8_t)d ? 1 : d==(int16_t)d ? 2 : 3;
            encoded.b->str[4+i/4]|=code<<(2*(i%4));
            encoded.word(d,1u<<(code-1));
        }
        compressed(encoded);
    }
};

struct Name {
    const char* text;
    uint32_t index;
    uint32_t space;
    static uint64_t hash(const void* p,uint64_t a,uint64_t b) {
        auto key=(const Name*)p;
        return hashmap_sip(key->text,strlen(key->text),a,b)^key->space;
    }
    static int compare(const void* a,const void* b,void*) {
        auto x=(const Name*)a,y=(const Name*)b;
        return x->space==y->space ? strcmp(x->text,y->text) : 1;
    }
};
struct PathNode {
    uint32_t token,first,last,next;
    bool has_spec;
};
struct Writer : Wire {
    Pool* pool=pool_create();
    struct hashmap* names=hashmap_new(sizeof(Name),128,0,0,Name::hash,Name::compare,nullptr,nullptr);
    const char* error=nullptr;
    uint64_t origin;
    size_t budget=32000000;
    Buffer values,tokens,reps;
    ArrayList<uint32_t> strings,keys,sets,owners,begins,kinds;
    ArrayList<PathNode> paths;
    uint32_t token_count=0;
    bool empty_path=false;
    static constexpr uint32_t missing=UINT32_MAX;
    explicit Writer(size_t offset):origin(offset) {}
    ~Writer() { if (names) hashmap_free(names); if (pool) pool_destroy(pool); }
    uint64_t fail(const char* msg) { if (!error) error=msg; return 0; }
    bool ok() {
        if (values.bad || tokens.bad || reps.bad) fail("USDC: value area too large");
        if (!budget) fail("USDC: work limit exceeded");
        if (error) return false;
        --budget;
        return true;
    }
    template<class T> void push(ArrayList<T>& list,T v) {
        if (list.size()>=8000000 || !list.append(v)) fail("USDC: table allocation or count limit");
    }
    const char* text(ItemReader r) {
        if (r.isSymbol()) return r.asSymbol()->chars;
        if (!r.isString() || strlen(r.cstring())!=r.item().get_len()) {
            fail("USDC: expected text without embedded NUL"); return "";
        }
        return r.cstring();
    }
    uint32_t intern(const char* s,uint32_t space=0) {
        if (!s || !ok()) return fail("USDC: missing name");
        Name entry{s,0,space};
        if (auto found=(const Name*)hashmap_get(names,&entry)) return found->index;
        if (space==0) {
            if (token_count>=8000000) return fail("USDC: token limit");
            entry.index=token_count++;
            tokens.put(s,strlen(s)+1);
        } else if (space==1) {
            entry.index=(uint32_t)strings.size();
            push(strings,intern(s));
        } else entry.index=(uint32_t)paths.size();
        entry.text=pool_strdup(pool,s);
        if (!entry.text) return fail("USDC: cannot allocate token");
        hashmap_set(names,&entry);
        if (hashmap_oom(names)) return fail("USDC: token index allocation");
        return entry.index;
    }
    uint32_t path_child(uint32_t parent,const char* name,bool property=false) {
        if (!name || !*name || strlen(name)>1024 || strpbrk(name,"/.")) return fail("USDC: invalid path component");
        uint32_t id=intern(name,2+2*parent+property);
        if (error || id<paths.size()) return id;
        uint32_t token=intern(name);
        push(paths,PathNode{property ? 0u-token : token,0,0,0,false});
        if (error) return 0;
        auto& p=paths[parent];
        if (p.last) paths[p.last].next=id;
        else p.first=id;
        p.last=id;
        return id;
    }
    uint32_t path(const char* s) {
        if (!s || !*s) {
            // Reserve a real index with no encoded path entry for SdfPath().
            if (!empty_path) { push(paths,PathNode{}); empty_id=paths.size()-1; empty_path=true; }
            return empty_id;
        }
        if (*s!='/') return fail("USDC: only absolute prim and property paths are supported");
        uint32_t parent=0;
        bool prop=false;
        for (++s;*s && ok();) {
            size_t n=strcspn(s,"/.");
            if (!n || n>1024 || (prop && s[n])) return fail("USDC: malformed path");
            char name[1025]; memcpy(name,s,n); name[n]=0;
            parent=path_child(parent,name,prop);
            s+=n;
            if (*s) { prop=*s++=='.'; if (!*s) return fail("USDC: incomplete path"); }
        }
        return parent;
    }
    uint32_t empty_id=0;
    static uint64_t rep(unsigned id,uint64_t offset,bool small=false,bool many=false) {
        return ((uint64_t)many<<63)|((uint64_t)small<<62)|((uint64_t)id<<48)|offset;
    }
    uint64_t indirect(unsigned id) { return rep(id,origin+values.size()); }
    uint64_t token(const char* name) { return rep(VToken,intern(name),true); }
    uint64_t lane(unsigned id,ItemReader v) {
        if (id==VString || id==VToken || id==VAssetPath) return intern(text(v),id==VToken ? 0 : 1);
        if (id==VHalf) {
            double d;
            if (!item_try_to_double(v.item(),&d) || (isfinite(d) && fabs(d)>65504))
                return fail("USDC: invalid half");
            return f32_to_f16_bits((float)d);
        }
        static const BinaryFieldKind kinds[]={BINARY_FIELD_BOOL,BINARY_FIELD_BOOL,BINARY_FIELD_U8,
            BINARY_FIELD_I32,BINARY_FIELD_U32,BINARY_FIELD_I64,BINARY_FIELD_U64,BINARY_FIELD_F32,
            BINARY_FIELD_F32,BINARY_FIELD_F64};
        uint64_t bits;
        if (id>VDouble || !binary_schema_scalar_bits(kinds[id],v.item(),&bits))
            return fail("USDC: numeric value out of range");
        return bits;
    }
    static unsigned width(unsigned id) {
        if (id<=VUChar) return 1;
        if (id==VHalf) return 2;
        return id==VDouble || id==VInt64 || id==VUInt64 ? 8 : 4;
    }
    void store(ItemReader v,unsigned id) {
        unsigned dim=dimension(id),kind=component(id);
        if (dim==1) { values.word(lane(kind,v),width(kind)); return; }
        if (asset_count(v)!=dim) { fail("USDC: incorrect tuple width"); return; }
        auto a=v.asArray();
        for (unsigned i=0;i<dim;i++) {
            if (id<=VMatrix4d) {
                auto row=a.get(i);
                if (asset_count(row)!=dim) { fail("USDC: invalid matrix"); return; }
                for (unsigned j=0;j<dim;j++) values.word(lane(kind,row.asArray().get(j)),8);
            } else {
                // GfQuat stores imaginary components ahead of the real part.
                unsigned index=id<VVec2d ? (i+1)%4 : i;
                values.word(lane(kind,a.get(index)),width(kind));
            }
        }
    }
    uint64_t typed(const char* type,ItemReader v,unsigned depth=0) {
        if (!ok() || !type || depth>40) return fail("USDC: invalid declaration or depth");
        if (v.asElement().hasTag("block")) return rep(VBlock,0,true);
        if (!strcmp(type,"dictionary")) return dictionary(v,depth+1);
        bool many=str_iends_with_const(type,strlen(type),"[]");
        unsigned id=VBool;
        while (id<VDictionary && !compatible(type,rep(id,0,false,many))) ++id;
        if (id==VDictionary) {
            if (compatible(type,rep(VTimeCode,0,false,many))) id=VTimeCode;
            else return fail("USDC: unsupported property type");
        }
        if (many) {
            if (!v.isArray()) return fail("USDC: expected array");
            auto a=v.asArray();
            if (!a.length()) return rep(id,0,false,true);
            uint64_t result=rep(id,origin+values.size(),false,true);
            values.word(a.length());
            for (int64_t i=0;i<a.length() && ok();i++) store(a.get(i),id);
            return result;
        }
        // GfVec2h occupies exactly one inline word. OpenUSD always reads
        // both halves from the ValueRep payload, even for non-integral lanes.
        if (id==VVec2h) {
            if (asset_count(v)!=2) return fail("USDC: incorrect half2 width");
            auto a=v.asArray();
            uint64_t lo=lane(VHalf,a.get(0));
            return rep(id,lo|(lane(VHalf,a.get(1))<<16),true);
        }
        if (id==VAssetPath) return rep(id,intern(text(v)),true);
        if (id<=VToken && width(id)<=4) return rep(id,lane(id,v),true);
        uint64_t result=indirect(id);
        store(v,id);
        return result;
    }
    uint64_t dictionary(ItemReader v,unsigned depth) {
        auto dict=v.asElement();
        if (!dict.hasTag("dictionary") || depth>40) return fail("USDC: expected dictionary");
        if (!dict.childCount()) return rep(VDictionary,0,true);
        auto result=indirect(VDictionary);
        values.word(dict.childCount());
        for (int64_t i=0;i<dict.childCount() && ok();i++) {
            auto f=dict.childAt(i).asElement();
            values.word(intern(f.get_attr("key").cstring(),1),4);
            size_t start=values.size();
            values.word(0);
            auto r=typed(f.get_attr("dtype").cstring(),f.get_attr("value"),depth);
            if (!ok()) return 0;
            // Relative jump skips the child's out-of-line data to its ValueRep.
            uint64_t delta=values.size()-start;
            for (int j=0;j<8;j++) values.b->str[start+j]=(char)(delta>>(8*j));
            values.word(r);
        }
        return result;
    }
    void begin(uint32_t path,unsigned kind) {
        if (!ok()) return;
        if (path>=paths.size() || paths[path].has_spec) { fail("USDC: duplicate specification"); return; }
        paths[path].has_spec=true;
        push(owners,path);
        push(kinds,(uint32_t)kind);
        push(begins,(uint32_t)sets.size());
    }
    void field(const char* key,uint64_t value) {
        if (!ok()) return;
        push(sets,(uint32_t)keys.size());
        push(keys,intern(key));
        reps.word(value);
    }
    void vector(const char* key,const ArrayList<uint32_t>& ids) {
        if (!ids.size()) return;
        field(key,indirect(VTokenVector));
        values.word(ids.size());
        for (size_t i=0;i<ids.size();i++) values.word(ids[i],4);
    }
    static const char* attr(ElementReader node,const char* k) {
        auto value=node.get_attr(k);
        auto p=value.cstring();
        return p && strlen(p)==value.item().get_len() ? p : nullptr;
    }
    static bool is(ElementReader n,const char* k,const char* v) { return asset_is(attr(n,k),v); }
    static size_t count(ItemReader v) {
        return v.isArray() ? asset_count(v) : v.asElement().hasTag("block") ? 0 : 1;
    }
    static ItemReader at(ItemReader v,size_t i) { return v.isArray() ? asset_at(v,i) : v; }
    void offsets(ElementReader arc) {
        double offset=0,scale=1;
        for (int64_t i=0;i<arc.childCount();i++) {
            auto m=arc.childAt(i).asElement();
            double x=asset_number(m.get_attr("value"));
            if (!isfinite(x)) { fail("USDC: invalid layer offset"); return; }
            if (is(m,"key","offset")) offset=x;
            else if (is(m,"key","scale")) scale=x;
            else { fail("USDC: unsupported arc metadata"); return; }
        }
        values.real(offset);
        values.real(scale);
    }
    void sublayers(ItemReader v) {
        field("subLayers",indirect(VStringVector));
        values.word(count(v));
        for (size_t i=0;i<count(v) && ok();i++)
            values.word(intern(attr(at(v,i).asElement(),"src"),1),4);
        field("subLayerOffsets",indirect(VLayerOffsets));
        values.word(count(v));
        for (size_t i=0;i<count(v) && ok();i++) offsets(at(v,i).asElement());
    }
    void arc(ElementReader a,unsigned id) {
        if (!a.hasTag("arc")) { fail("USDC: expected a composition arc"); return; }
        const char* src=attr(a,"src");
        const char* target=attr(a,"target");
        if ((!src || !*src) && (!target || !*target)) { fail("USDC: empty arc"); return; }
        values.word(intern(src ? src : "",1),4);
        values.word(path(target),4);
        offsets(a);
        if (id==VReferenceList) values.word(0);
    }
    // Combine multiple authored edits into the one list operation stored on a spec.
    void list(ElementReader parent,const char* tag,const char* key,const char* wire,unsigned id) {
        ItemReader entries[6];
        static const char* ops[]={nullptr,"add","prepend","append","delete","reorder"};
        static const unsigned bits[]={3,4,32,64,8,16};
        unsigned flags=0;
        for (int64_t i=0;i<parent.childCount() && ok();i++) {
            auto f=parent.childAt(i).asElement();
            if (!f.hasTag(tag) || !is(f,"key",key) || !f.has_attr("value")) continue;
            const char* op=attr(f,"op");
            unsigned k=0;
            if (op) for (k=1;k<6 && strcmp(op,ops[k]);k++) {}
            if (k==6 || (flags&bits[k]) || (flags && (k==0 || (flags&1)))) {
                fail("USDC: incompatible list edits"); return;
            }
            flags|=bits[k];
            entries[k]=f.get_attr("value");
        }
        if (!flags) return;
        field(wire,indirect(id));
        values.word(flags,1);
        for (int k=0;k<6;k++) if (flags&bits[k]) {
            auto v=entries[k];
            values.word(count(v));
            for (size_t j=0;j<count(v) && ok();j++) {
                auto e=at(v,j);
                if (id==VReferenceList || id==VPayloadList) arc(e.asElement(),id);
                else if (id==VPathList) values.word(path(text(e)),4);
                else values.word(intern(text(e),id==VStringList ? 1 : 0),4);
            }
        }
    }
    void metadata(ElementReader parent) {
        static const struct {const char* name; const char* wire; unsigned id;} lists[]={
            {"references","references",VReferenceList},{"payload","payload",VPayloadList},
            {"inherits","inheritPaths",VPathList},{"specializes","specializes",VPathList},
            {"variantSets","variantSetNames",VStringList},{"apiSchemas","apiSchemas",VTokenList}};
        unsigned handled=0;
        for (int64_t i=0;i<parent.childCount() && ok();i++) {
            auto f=parent.childAt(i).asElement();
            if (!f.hasTag("meta")) continue;
            const char* key=attr(f,"key");
            auto v=f.get_attr("value");
            if (!key || v.isNull()) { fail("USDC: invalid metadata"); return; }
            bool found=false;
            for (unsigned j=0;j<sizeof(lists)/sizeof(*lists);j++) {
                if (strcmp(lists[j].name,key)) continue;
                if (!(handled&(1u<<j))) list(parent,"meta",key,lists[j].wire,lists[j].id);
                handled|=1u<<j;
                found=true; break;
            }
            if (found) continue;
            if (f.has_attr("op")) { fail("USDC: unsupported metadata list operation"); return; }
            if (!strcmp(key,"subLayers")) sublayers(v);
            else if (!strcmp(key,"variants") && v.isMap()) {
                field("variantSelection",indirect(VVariantSelections));
                auto map=v.asMap();
                values.word(map.size());
                auto iter=map.entries();
                const char* k; ItemReader choice;
                while (ok() && iter.next(&k,&choice)) {
                    values.word(intern(k,1),4);
                    values.word(intern(text(choice),1),4);
                }
            } else if (!strcmp(key,"relocates") && v.isArray()) {
                field("layerRelocates",indirect(VRelocates));
                values.word(asset_count(v));
                for (size_t j=0;j<asset_count(v) && ok();j++) {
                    auto pair=asset_at(v,j).asElement();
                    values.word(path(attr(pair,"from")),4);
                    values.word(path(attr(pair,"to")),4);
                }
            } else if (v.asElement().hasTag("dictionary")) field(key,dictionary(v,0));
            else if (v.isBool()) field(key,typed("bool",v));
            else if (v.isNumber()) field(key,typed("double",v));
            else if (v.isString() || v.isSymbol()) {
                bool str=!strcmp(key,"documentation") || !strcmp(key,"comment") || !strcmp(key,"displayName") ||
                    !strcmp(key,"displayGroup") || !strcmp(key,"copyright");
                field(key,typed(str ? "string" : "token",v));
            } else if (v.isArray()) field(key,typed("token[]",v));
            else fail("USDC: unsupported metadata value");
        }
    }
    struct Property {
        const char* key;
        const char* connection;
        ElementReader decl;
        ElementReader connected;
    };
    void property(ElementReader parent,uint32_t owner,const Property& p) {
        auto f=p.decl;
        bool rel=is(f,"dtype","rel");
        begin(path_child(owner,p.key,true),rel ? Relationship : Attribute);
        if (error) return;
        if (!rel || f.has_attr("custom")) field("custom",rep(VBool,f.has_attr("custom"),true));
        if (!rel) field("typeName",token(attr(f,"dtype")));
        if (is(f,"variability","config")) { fail("USDC: config variability is unsupported"); return; }
        field("variability",rep(VVariability,rel || is(f,"variability","uniform"),true));
        if (rel) list(parent,"prop",p.key,"targetPaths",VPathList);
        else {
            if (!is(f,"key",p.key)) {
                if (!p.connection) { fail("USDC: missing declaration"); return; }
            } else if (f.has_attr("value")) field("default",typed(attr(f,"dtype"),f.get_attr("value")));
            if (p.connection) list(parent,"prop",p.connection,"connectionPaths",VPathList);
        }
        metadata(f);
        if (p.connection && is(f,"key",p.key)) metadata(p.connected);
        push(sets,missing);
    }
    void body(ElementReader node,uint32_t owner,unsigned kind,unsigned depth) {
        if (!ok() || depth>72) { fail("USDC: invalid scene depth"); return; }
        begin(owner,kind);
        if (error) return;
        if (kind==Prim) {
            if (!is(node,"kind","class") && !is(node,"kind","over") && !is(node,"kind","def")) {
                fail("USDC: invalid specifier"); return;
            }
            field("specifier",rep(VSpecifier,is(node,"kind","class") ? 2 : is(node,"kind","over"),true));
        }
        if (node.has_attr("schema")) field("typeName",token(attr(node,"schema")));
        metadata(node);
        ArrayList<uint32_t> children,props,variants;
        ArrayList<Property> properties;
        for (int64_t i=0;i<node.childCount() && ok();i++) {
            auto child=node.childAt(i).asElement();
            if (child.hasTag("spec")) push(children,intern(attr(child,"name")));
            else if (child.hasTag("variant")) {
                uint32_t id=intern(attr(child,"set"));
                size_t j=0;
                while (j<variants.size() && variants[j]!=id) ++j;
                if (j==variants.size()) push(variants,id);
            } else if (child.hasTag("prop")) {
                const char* key=attr(child,"key");
                if (!key || !attr(child,"dtype") || str_iends_with_const(key,strlen(key),".timeSamples")) {
                    fail("USDC: expected a static property declaration"); return;
                }
                size_t len=strlen(key);
                bool connect=str_iends_with_const(key,len,".connect");
                const char* name=connect ? pool_dup_n(pool,key,len-8) : key;
                if (!name) { fail("USDC: cannot allocate property name"); return; }
                uint32_t id=intern(name);
                size_t j=0;
                while (j<props.size() && props[j]!=id && ok()) ++j;
                if (j==props.size()) {
                    push(props,id);
                    push(properties,Property{name,connect ? key : nullptr,child,child});
                } else if (ok()) {
                    auto& prior=properties[j];
                    if (!is(prior.decl,"dtype",attr(child,"dtype"))) {
                        fail("USDC: conflicting property types"); return;
                    }
                    if (connect) { prior.connection=key; prior.connected=child; }
                    else if (prior.connection && !is(prior.decl,"key",name)) prior.decl=child;
                    else if (!is(child,"dtype","rel")) { fail("USDC: duplicate property"); return; }
                }
            } else if (!child.hasTag("meta")) { fail("USDC: unknown layer member"); return; }
        }
        vector("primChildren",children);
        vector("properties",props);
        vector("variantSetChildren",variants);
        push(sets,missing);
        for (size_t i=0;i<properties.size() && ok();i++) property(node,owner,properties[i]);
        for (int64_t i=0;i<node.childCount() && ok();i++) {
            auto child=node.childAt(i).asElement();
            if (child.hasTag("spec")) body(child,path_child(owner,attr(child,"name")),Prim,depth+1);
        }
        for (size_t j=0;j<variants.size() && ok();j++) {
            ArrayList<uint32_t> selections;
            const char* set=nullptr;
            for (int64_t i=0;i<node.childCount() && ok();i++) {
                auto v=node.childAt(i).asElement();
                if (!v.hasTag("variant") || intern(attr(v,"set"))!=variants[j]) continue;
                set=attr(v,"set");
                const char* name=attr(v,"name");
                if (!name || !set || strlen(name)+strlen(set)>1020) { fail("USDC: invalid variant"); return; }
                push(selections,intern(name));
                char path[1025];
                snprintf(path,sizeof(path),"{%s=%s}",set,name);
                body(v,path_child(owner,path),Variant,depth+1);
            }
            if (!set || error) return;
            char path[1025];
            snprintf(path,sizeof(path),"{%s=}",set);
            begin(path_child(owner,path),VariantSet);
            vector("variantChildren",selections);
            push(sets,missing);
        }
    }
    // The path section is a preorder traversal. A positive jump skips the
    // entire subtree to the next sibling, negative values end a sibling run.
    void traverse(uint32_t index,ArrayList<uint32_t>& ids,ArrayList<uint32_t>& labels,
            ArrayList<uint32_t>& jumps,unsigned depth) {
        if (depth>72) { fail("USDC: path depth exceeded"); return; }
        for (;;) {
            if (!ok()) return;
            auto node=paths[index];
            size_t pos=ids.size();
            push(ids,index);
            push(labels,node.token);
            push(jumps,0u);
            if (node.first) traverse(node.first,ids,labels,jumps,depth+1);
            if (error) return;
            jumps[pos]=node.next ? (node.first ? ids.size()-pos : 0) : (node.first ? -1 : -2);
            if (!node.next) return;
            index=node.next;
        }
    }
    Item pack(Item layer) {
        if (!pool || !names || !asset_read(layer).asElement().hasTag("usdLayer"))
            return err2it_or_error(err_create_heap(ERR_FORMAT_ERROR,"USDC: expected a USD layer",nullptr));
        // Token zero cannot represent a property because its path ID is negated.
        push(paths,PathNode{intern(""),0,0,0,false});
        body(asset_read(layer).asElement(),0,PseudoRoot,0);
        ArrayList<uint32_t> ids,labels,jumps;
        traverse(0,ids,labels,jumps,0);
        if (!ok()) return err2it_or_error(err_create_heap(ERR_FORMAT_ERROR,error,nullptr));
        Buffer tables[6];
        tables[0].word(token_count);
        tables[0].word(tokens.size());
        tables[0].compressed(tokens);
        tables[1].word(strings.size());
        for (size_t i=0;i<strings.size();i++) tables[1].word(strings[i],4);
        tables[2].word(keys.size());
        tables[2].integers(keys);
        tables[2].compressed(reps);
        tables[3].word(sets.size());
        tables[3].integers(sets);
        tables[4].word(paths.size());
        tables[4].word(ids.size());
        tables[4].integers(ids);
        tables[4].integers(labels);
        tables[4].integers(jumps);
        tables[5].word(owners.size());
        tables[5].integers(owners);
        tables[5].integers(begins);
        tables[5].integers(kinds);
        RootFrame roots(2);
        Rooted<Array*> result(roots,array_plain());
        Rooted<Item> bytes(roots,ItemNull);
        size_t total=origin;
        for (int i=0;i<7;i++) {
            auto& b=i ? tables[i-1] : values;
            if (b.bad || b.size()>SCENE_ASSET_BUFFER_LIMIT-total)
                return err2it_or_error(err_create_heap(ERR_FORMAT_ERROR,"USDC: oversized table data",nullptr));
            total+=b.size();
            bytes.set(b.size() ? heap_binary_value_from_bytes(b.data(),b.size()) : ItemNull);
            if (item_is_error(bytes.get())) return bytes.get();
            array_push_verbatim(result.get(),bytes.get());
        }
        return {.array=result.get()};
    }
};
} // namespace

extern "C" Item fn_usdc_pack(Item layer,Item offset) {
    int64_t origin;
    if (!lambda_item_to_int64_exact(offset,&origin) || origin<0 || (uint64_t)origin>SCENE_ASSET_BUFFER_LIMIT)
        return err2it_or_error(err_create_heap(ERR_FORMAT_ERROR,"USDC: invalid value origin",nullptr));
    RootFrame roots(1);
    Rooted<Item> held(roots,layer);
    return Writer(origin).pack(held.get());
}
