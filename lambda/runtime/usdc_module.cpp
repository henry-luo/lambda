// Crate structural tables and ValueReps. The byte layout is declared in lambda.scene.usdc.
#include "transpiler.hpp"
#include "usd_layer.hpp"
#include "binary_schema.hpp"
#include "lambda/input/input-scene3d.hpp"
#include "lib/str.h"
#include "lambda-error.h"
#include "lambda-number-runtime.hpp"
#include "lambda/core/mark_reader.hpp"
#include "lib/strbuf.h"
#include "lib/mempool.h"
#include <math.h>

namespace {
// All reads, including reads from inflated blocks, stay inside their own extent.
struct Cursor {
    const uint8_t* p;
    size_t left;
    const uint8_t* take(size_t n) {
        if (!p || n>left) { p=nullptr; left=0; return nullptr; }
        const uint8_t* bytes=p;
        p+=n; left-=n;
        return bytes;
    }
    uint64_t read(unsigned width=8) {
        const uint8_t* b=take(width);
        uint64_t v=0;
        if (b) while (width) v=(v<<8)|b[--width];
        return v;
    }
    uint32_t index() { return (uint32_t)read(4); }
    bool done() const { return p && !left; }
};

// TfFastCompression prefixes a single raw LZ4 block with zero. Multi-chunk
// streams use a chunk count and a little-endian byte length for each block.
static bool lz4_block(Cursor src,uint8_t* dest,size_t cap,size_t& used) {
    size_t base=used;
    auto length=[&](size_t n) {
        if (n==15) {
            unsigned byte;
            do { byte=src.read(1); n+=byte; } while (byte==255 && n<=cap);
        }
        return n;
    };
    while (src.left) {
        uint8_t tag=src.read(1);
        size_t n=length(tag>>4);
        if (!src.p || n>src.left || n>cap-used) return false;
        memcpy(dest+used,src.take(n),n);
        used+=n;
        if (!src.left) return true;
        size_t distance=src.read(2);
        size_t run=length(tag&15)+4;
        if (!src.p || !distance || distance>used-base || run>cap-used) return false;
        // A match may overlap its own output.
        while (run--) { dest[used]=dest[used-distance]; ++used; }
    }
    return false;
}

// Persistent wire IDs from OpenUSD sdf/crateDataTypes.h and SdfSpecType.
enum ValueType : unsigned {
    VBool=1, VUChar=2, VInt=3, VUInt=4, VInt64=5, VUInt64=6, VHalf=7, VFloat=8,
    VDouble=9, VString=10, VToken=11, VAssetPath=12, VMatrix2d=13, VMatrix3d=14,
    VMatrix4d=15, VQuatd=16, VVec2d=19, VVec2h=21, VVec4i=30, VDictionary=31,
    VTokenList=32, VStringList=33, VPathList=34, VReferenceList=35, VTokenVector=41,
    VVariantSelections=45, VTimeSamples=46, VPayload=47, VLayerOffsets=49,
    VStringVector=50, VBlock=51, VPayloadList=55, VTimeCode=56, VRelocates=58,
};
enum SpecType : unsigned {
    Attribute=1, Prim=6, PseudoRoot=7, Relationship=8, Variant=10, VariantSet=11,
};

struct Table { size_t count; Cursor bytes; };
struct Field { const char* key; uint64_t rep; };
struct Node {
    const char* name;
    Node *parent,*first,*last,*next;
    uint32_t kind;
    uint32_t* fields;
    bool property;
    uint32_t name_id;
    bool emitted;
};
struct Crate {
    lambda::SceneAsset layer;
    MarkBuilder& builder;
    Pool* pool;
    Binary* source=nullptr;
    Crate(Input* input,Pool* scratch) : layer(input,"usdLayer"), builder(layer.ctx.builder), pool(scratch) {}
    const char* error=nullptr;
    Cursor data={};
    int minor=0;
    size_t budget=256u<<20;
    size_t work=32000000; // also bounds expansion from repeated table references
    size_t token_count=0,string_count=0,path_count=0,field_count=0;
    const char** tokens=nullptr;
    uint32_t* strings=nullptr;
    Field* fields=nullptr;
    Node *paths=nullptr,*root=nullptr;
    Node** by_name=nullptr;

    bool fail(const char* msg) { if (!error) error=msg; return false; }
    bool charge(size_t n=1) {
        if (error || n>work) return fail("USDC: layer budget exceeded");
        work-=n;
        return true;
    }
    template<class T> T* alloc(size_t n) {
        if (error || n>budget/sizeof(T)) { fail("USDC: table budget exceeded"); return nullptr; }
        budget-=sizeof(T)*n;
        T* v=(T*)pool_calloc(pool,n ? n*sizeof(T) : 1);
        if (!v) fail("USDC: cannot allocate table");
        return v;
    }
    Cursor inflate(Cursor& src,size_t cap) {
        uint64_t n=src.read();
        if (!n || n>src.left) { fail("USDC: invalid compressed extent"); return {}; }
        Cursor in={src.take(n),(size_t)n};
        unsigned chunks=in.read(1);
        uint8_t* result=alloc<uint8_t>(cap);
        size_t used=0;
        for (unsigned i=0;i<(chunks?chunks:1);i++) {
            size_t len=chunks?in.index():in.left;
            if (!result || len>in.left || !lz4_block({in.take(len),len},result,cap,used)) {
                fail("USDC: invalid LZ4 block"); return {};
            }
        }
        if (!in.done()) { fail("USDC: trailing compression data"); return {}; }
        return {result,used};
    }
    // Two-bit selectors choose the common delta or a signed delta of
    // one quarter, one half or the full integer width. Addition wraps.
    template<class T=uint32_t> T* integers(Cursor& src,size_t n) {
        if (!charge(n)) return nullptr;
        size_t codes=(n+3)/4;
        Cursor decoded=inflate(src,sizeof(T)*(n+1)+codes);
        uint64_t common=decoded.read(sizeof(T)),prev=0;
        const uint8_t* flags=decoded.take(codes);
        T* values=alloc<T>(n);
        if (!flags || !values) { fail("USDC: truncated integer codes"); return nullptr; }
        for (size_t i=0;i<n;i++) {
            unsigned code=(flags[i/4]>>(2*(i%4)))&3;
            uint64_t delta=common;
            if (code) {
                unsigned width=sizeof(T)>>(3-code);
                uint64_t sign=UINT64_C(1)<<(8*width-1);
                delta=(decoded.read(width)^sign)-sign;
            }
            values[i]=(T)(prev+=delta);
        }
        if (!decoded.done()) { fail("USDC: invalid delta stream"); return nullptr; }
        return values;
    }
    const char* token(uint32_t i) {
        if (i<token_count) return tokens[i];
        fail("USDC: bad token index"); return "";
    }
    const char* string_at(uint32_t i) {
        if (i<string_count) return token(strings[i]);
        fail("USDC: bad string index"); return "";
    }
    bool read_text(Table t,Table s) {
        uint64_t size=t.bytes.read();
        if (size>budget || t.count>size || s.count!=s.bytes.left/4) return fail("USDC: invalid text table");
        Cursor raw=inflate(t.bytes,size);
        tokens=alloc<const char*>(token_count=t.count);
        strings=alloc<uint32_t>(string_count=s.count);
        if (!tokens || !strings || raw.left!=size) return false;
        for (size_t i=0;i<t.count;i++) {
            auto end=(const uint8_t*)memchr(raw.p,0,raw.left);
            if (!end) return fail("USDC: unterminated token");
            if (!str_utf8_valid((const char*)raw.p,end-raw.p)) return fail("USDC: malformed UTF-8 token");
            tokens[i]=(const char*)raw.take(end-raw.p+1);
        }
        for (size_t i=0;i<s.count;i++) if ((strings[i]=s.bytes.index())>=token_count)
            return fail("USDC: bad string table");
        return t.bytes.done() && raw.done() && s.bytes.done();
    }
    // Jumps delimit sibling subtrees. Traversal order is independent of path IDs.
    bool branch(Node* parent,size_t begin,size_t end,uint32_t* ids,uint32_t* names,
            uint32_t* jumps,unsigned depth) {
        if (depth>72 || begin>=end) return fail("USDC: invalid path depth");
        while (begin<end) {
            size_t i=begin++;
            if (ids[i]>=path_count || paths[ids[i]].name) return fail("USDC: invalid or repeated path");
            Node* node=&paths[ids[i]];
            node->parent=parent;
            node->property=(int32_t)names[i]<0;
            node->name_id=node->property ? 0u-names[i] : names[i];
            node->name=token(node->name_id);
            if (error) return false;
            if (!parent) {
                if (root) return fail("USDC: multiple root paths");
                root=node;
            }
            int32_t jump=(int32_t)jumps[i];
            if (jump < -2 || (jump>0 && (size_t)jump>=end-i)) return fail("USDC: invalid path jump");
            if (jump>0 || jump==-1) {
                size_t limit=jump>0 ? i+jump : end;
                if (!branch(node,begin,limit,ids,names,jumps,depth+1)) return false;
                begin=limit;
            }
            if ((jump<0)!=(begin==end)) return fail("USDC: inconsistent path tree");
        }
        return true;
    }
    bool read_paths(Table t) {
        uint64_t n=t.bytes.read();
        if (!n || n>t.count) return fail("USDC: invalid path count");
        paths=alloc<Node>(path_count=t.count);
        auto ids=integers(t.bytes,n);
        auto names=integers(t.bytes,n);
        auto jumps=integers(t.bytes,n);
        return paths && ids && names && jumps && t.bytes.done() && branch(nullptr,0,n,ids,names,jumps,0);
    }
    bool read_specs(Table f,Table sets,Table specs) {
        uint32_t* keys=integers(f.bytes,f.count);
        Cursor reps=inflate(f.bytes,8*f.count);
        fields=alloc<Field>(field_count=f.count);
        if (!fields || !keys || !f.bytes.done() || reps.left!=8*f.count) return false;
        for (size_t i=0;i<f.count;i++) fields[i]={token(keys[i]),reps.read()};
        auto indices=integers(sets.bytes,sets.count);
        auto ids=integers(specs.bytes,specs.count);
        auto starts=integers(specs.bytes,specs.count);
        auto kinds=integers(specs.bytes,specs.count);
        if (error || !indices || !ids || !starts || !kinds || !sets.bytes.done() ||
                !specs.bytes.done() || !sets.count || indices[sets.count-1]!=UINT32_MAX) return false;
        for (size_t i=0;i<sets.count;i++) if (indices[i]!=UINT32_MAX && indices[i]>=field_count)
            return fail("USDC: invalid field index");
        for (size_t i=0;i<specs.count;i++) {
            if (ids[i]>=path_count || starts[i]>=sets.count || (starts[i] && indices[starts[i]-1]!=UINT32_MAX))
                return fail("USDC: invalid spec index");
            Node* node=&paths[ids[i]];
            if (!node->name || node->kind || !kinds[i] || kinds[i]>VariantSet) return fail("USDC: invalid spec");
            node->fields=indices+starts[i];
            node->kind=kinds[i];
            if (Node* parent=node->parent) {
                if (parent->last) parent->last->next=node;
                else parent->first=node;
                parent->last=node;
            }
        }
        return root && root->kind==PseudoRoot;
    }
    static unsigned type(uint64_t rep) { return (rep>>48)&255; }
    static bool inlined(uint64_t rep) { return (rep>>62)&1; }
    static bool array(uint64_t rep) { return rep>>63; }
    static uint64_t payload(uint64_t rep) { return rep&UINT64_C(0xffffffffffff); }
    static const char* dtype(unsigned id) {
        static const char* names[]={"","bool","uchar","int","uint","int64","uint64",
            "half","float","double","string","token","asset","matrix2d","matrix3d","matrix4d",
            "quatd","quatf","quath","double2","float2","half2","int2","double3","float3",
            "half3","int3","double4","float4","half4","int4","dictionary"};
        return id<VTokenList ? names[id] : id==VTimeCode ? "timecode" : "";
    }
    Cursor indirect(uint64_t rep) {
        uint64_t at=payload(rep);
        if (inlined(rep) || at<88 || at>=data.left) { fail("USDC: invalid value offset"); return {}; }
        return {data.p+at,data.left-at};
    }
    // Only the role declaration lives on the property. Values keep their
    // actual Crate representation, including widths in untyped metadata.
    Item string(const char* value) {
        if (!charge(strlen(value))) return ItemNull;
        return layer.text(value);
    }
    Item field(Item parent,const char* key,const char* declaration=nullptr,const char* op=nullptr) {
        Item result=layer.element(declaration ? "prop" : "meta");
        layer.attr(result,"key",string(key));
        if (declaration) layer.attr(result,"dtype",string(declaration));
        if (op) layer.attr(result,"op",string(op));
        layer.append(parent,result);
        return result;
    }
    void set(Item node,Item value) {
        if (!error) layer.attr(node,"value",value);
    }
    void meta(Item parent,const char* key,Item value) {
        set(field(parent,key),value);
    }
    Item invalid(const char* msg) { fail(msg); return ItemNull; }
    static double real(Cursor& c,unsigned width) {
        uint64_t bits=c.read(width);
        if (width==2) return f16_bits_to_f32((uint16_t)bits);
        if (width==4) { uint32_t word=bits; float f; memcpy(&f,&word,4); return f; }
        double d; memcpy(&d,&bits,8); return d;
    }
    Item path(uint32_t id,bool optional=false) {
        if (id>=path_count) return invalid("USDC: invalid target index");
        Node* stack[74]; size_t n=0;
        Node* node=paths+id;
        if (!node->name) return optional ? ItemNull : invalid("USDC: unresolved path");
        while (node->parent) { stack[n++]=node; node=node->parent; }
        StrBuf* name=strbuf_new();
        if (!n) strbuf_append_char(name,'/');
        while (n) {
            node=stack[--n];
            if (!charge(strlen(node->name)+1)) break;
            strbuf_append_char(name,node->property ? '.' : '/');
            strbuf_append_str(name,node->name);
        }
        Item result=error ? ItemNull : layer.text(name->str);
        strbuf_free(name);
        return result;
    }
    static unsigned component(unsigned id) {
        if (id>=VMatrix2d && id<=VMatrix4d) return VDouble;
        if (id>=VQuatd && id<VVec2d) return VDouble-(id-VQuatd);
        if (id>=VVec2d && id<=VVec4i) {
            static const unsigned lanes[]={VDouble,VFloat,VHalf,VInt};
            return lanes[(id-VVec2d)%4];
        }
        return id==VTimeCode ? VDouble : id;
    }
    static unsigned dimension(unsigned id) {
        if (id>=VMatrix2d && id<=VMatrix4d) return 2+(id-VMatrix2d);
        if (id>=VQuatd && id<VVec2d) return 4;
        if (id>=VVec2d && id<=VVec4i) return 2+(id-VVec2d)/4;
        return 1;
    }
    // GfQuat stores (x,y,z,w). A USD value exposes the real component first.
    // Inlined matrices store only the diagonal. Vec2h is always bitwise.
    Item scalar(Cursor& c,unsigned id,bool small=false) {
        switch (id) {
        case VBool: {
            unsigned b=c.read(1);
            if (b>1) return invalid("USDC: invalid boolean");
            return builder.createBool(b!=0);
        }
        case VUChar: return {.item=u8_to_item(c.read(1))};
        case VInt: return {.item=i32_to_item((int32_t)c.index())};
        case VUInt: return {.item=u32_to_item(c.index())};
        case VInt64: return builder.createLong(small ? (int32_t)c.index() : (int64_t)c.read());
        case VUInt64: return builder.createUInt64(c.read(small?4:8));
        case VHalf: return {.item=NUM_SIZED_PACK(NUM_FLOAT16,c.read(2))};
        case VFloat: return {.item=NUM_SIZED_PACK(NUM_FLOAT32,c.index())};
        case VDouble: case VTimeCode: return builder.createFloat(real(c,small?4:8));
        case VString: return string(string_at(c.index()));
        case VToken: return string(token(c.index()));
        case VAssetPath: return string(small ? token(c.index()) : string_at(c.index()));
        default: break;
        }
        unsigned dim=dimension(id);
        if (dim==1 || (small && id>=VQuatd && id<VVec2d)) return invalid("USDC: unsupported scalar type");
        if (id==VVec2h) small=false;
        unsigned lane=component(id);
        auto result=builder.array();
        if (id<=VMatrix4d) {
            for (unsigned i=0;i<dim;i++) {
                auto row=builder.array();
                for (unsigned j=0;j<dim;j++)
                    row.append(small ? builder.createFloat(i==j ? (int8_t)c.read(1) : 0) : scalar(c,lane));
                result.append(row.final());
            }
        } else {
            Item parts[4];
            for (unsigned i=0;i<dim;i++) {
                if (!small) parts[i]=scalar(c,lane);
                else {
                    int v=(int8_t)c.read(1);
                    parts[i]=lane==VInt ? Item{.item=i32_to_item(v)} :
                        lane==VFloat ? Item{.item=f32_to_item(v)} :
                        lane==VHalf ? Item{.item=f16_to_item(v)} : builder.createFloat(v);
                }
            }
            for (unsigned i=0;i<dim;i++) result.append(parts[id<VVec2d ? (i+3)%4 : i]);
        }
        return result.final();
    }
    Item values(uint64_t rep) {
        unsigned id=type(rep);
        if (inlined(rep) || !*dtype(id) || id==VDictionary) return invalid("USDC: invalid array type");
        if (!payload(rep)) return builder.createArray();
        Cursor c=indirect(rep);
        if (minor<5 && c.index()!=1) return invalid("USDC: invalid array rank");
        uint64_t n=c.read(minor<7?4:8);
        if (!c.p || !charge(n)) return invalid("USDC: invalid array length");
        unsigned lane=component(id);
        if (lane>VDouble) {
            if ((rep>>61)&1 || n>c.left/4) return invalid("USDC: invalid text array");
            auto result=builder.array();
            for (size_t i=0;i<n && !error;i++) result.append(scalar(c,id));
            return result.final();
        }
        static const ArrayNumElemType types[]={ELEM_INT,ELEM_BOOL,ELEM_UINT8,ELEM_INT32,
            ELEM_UINT32,ELEM_INT64,ELEM_UINT64,ELEM_FLOAT16,ELEM_FLOAT32,ELEM_FLOAT64};
        ArrayNumElemType element=types[lane];
        size_t width=ELEM_TYPE_SIZE[element>>4];
        unsigned dim=dimension(id);
        int rank=dim==1 ? 1 : id<=VMatrix4d ? 3 : 2;
        int64_t dims[]={(int64_t)n,dim,dim};
        size_t lanes=n*dim*(rank==3?dim:1);
        if (lanes>lambda::SCENE_ASSET_BUFFER_LIMIT/width || !charge(lanes-n))
            return invalid("USDC: array exceeds the layer budget");
        bool quat=id>=VQuatd && id<VVec2d;
        bool compressed=((rep>>61)&1) && n>=16;
        if (!compressed) {
            const uint8_t* bytes=c.take(lanes*width);
            if (!bytes) return invalid("USDC: truncated array");
            if (lane==VBool) for (size_t i=0;i<n;i++)
                if (bytes[i]>1) return invalid("USDC: invalid boolean array");
            return numeric(bytes,element,rank,dims,lanes,width,quat);
        }
        if (id==VInt64 || id==VUInt64 || id==VInt || id==VUInt) {
            const void* payload=width==8 ? (const void*)integers<uint64_t>(c,n) : integers(c,n);
            return payload ? builder.createNumericArray(element,rank,dims,payload) : ItemNull;
        }
        if (id<VHalf || id>VDouble) return invalid("USDC: unsupported array compression");
        unsigned code=c.read(1);
        uint32_t lut=0;
        const uint8_t* table=nullptr;
        if (code=='t') {
            lut=c.index();
            table=c.take(width*lut);
            if (!lut || !table) return invalid("USDC: invalid float table");
        } else if (code!='i') return invalid("USDC: unknown float encoding");
        auto ints=integers(c,n);
        if (!ints) return ItemNull;
        Item result=builder.createNumericArray(element,rank,dims);
        if (get_type_id(result)!=LMD_TYPE_ARRAY_NUM) return invalid("USDC: cannot allocate float array");
        uint8_t* dst=(uint8_t*)result.array_num->data;
        for (size_t i=0;i<n;i++) {
            if (lut) {
                if (ints[i]>=lut) return invalid("USDC: bad float lookup");
                copy_lane(dst+i*width,table+width*ints[i],width);
            } else {
                int32_t v=(int32_t)ints[i];
                if (id==VFloat) ((float*)dst)[i]=(float)v;
                else if (id==VHalf) ((uint16_t*)dst)[i]=f32_to_f16_bits((float)v);
                else ((double*)dst)[i]=v;
            }
        }
        return result;
    }
    static bool little_endian() {
        const uint16_t one=1;
        return *(const uint8_t*)&one==1;
    }
    static void copy_lane(uint8_t* dst,const uint8_t* src,size_t width) {
        if (little_endian()) memcpy(dst,src,width);
        else for (size_t j=0;j<width;j++) dst[j]=src[width-j-1];
    }
    Item numeric(const uint8_t* bytes,ArrayNumElemType element,int rank,const int64_t* dims,
            size_t lanes,size_t width,bool quat) {
        if (little_endian() && !quat) {
            Item view=binary_schema_numeric_view(builder,source,bytes-data.p,element,rank,dims);
            if (get_type_id(view)==LMD_TYPE_ARRAY_NUM) return view;
            return builder.createNumericArray(element,rank,dims,bytes);
        }
        Item result=builder.createNumericArray(element,rank,dims);
        if (get_type_id(result)!=LMD_TYPE_ARRAY_NUM) return invalid("USDC: cannot allocate numeric array");
        uint8_t* dst=(uint8_t*)result.array_num->data;
        for (size_t i=0;i<lanes;i++) {
            size_t at=quat ? (i/4)*4+(i+3)%4 : i;
            copy_lane(dst+i*width,bytes+at*width,width);
        }
        return result;
    }
    // A nested dictionary ValueRep follows a relative forward jump.
    Item dictionary(Cursor& c,unsigned id,unsigned depth) {
        uint64_t n=c.read();
        if (!charge(n)) return ItemNull;
        auto selections=builder.map();
        auto moves=builder.array();
        Item dict=layer.element("dictionary");
        for (size_t i=0;i<n && !error;i++) {
            if (id==VRelocates) {
                Item pair=layer.element("relocation");
                layer.attr(pair,"from",path(c.index()));
                Item to=path(c.index(),true);
                layer.attr(pair,"to",get_type_id(to)==LMD_TYPE_NULL ? string("") : to);
                moves.append(pair);
                continue;
            }
            const char* key=string_at(c.index());
            if (id==VVariantSelections) selections.put(key,string(string_at(c.index())));
            else {
                uint64_t delta=c.read();
                if (delta<8 || delta-8>c.left) return invalid("USDC: bad dictionary jump");
                c.take(delta-8);
                uint64_t child=c.read();
                const char* name=dtype(type(child));
                if (!*name) return invalid("USDC: unsupported dictionary value");
                char decl[32];
                str_copy(decl,sizeof(decl),name,strlen(name));
                if (array(child)) memcpy(decl+strlen(name),"[]",3);
                set(field(dict,key,decl),value(child,depth+1));
            }
        }
        if (!c.p) return invalid("USDC: truncated dictionary");
        return id==VRelocates ? moves.final() : id==VVariantSelections ? selections.final() : dict;
    }
    void layer_offset(Item arc,Cursor& c) {
        double offset=real(c,8),scale=real(c,8);
        if (offset || scale!=1) {
            meta(arc,"offset",builder.createFloat(offset));
            meta(arc,"scale",builder.createFloat(scale));
        }
    }
    Item arc(Cursor& c,unsigned id) {
        Item result=layer.element("arc");
        const char* src=string_at(c.index());
        if (*src) layer.attr(result,"src",string(src));
        Item target=path(c.index(),*src!=0);
        if (get_type_id(target)!=LMD_TYPE_NULL) layer.attr(result,"target",target);
        if (id==VReferenceList || minor>=8) layer_offset(result,c);
        if (id==VReferenceList && c.read()) return invalid("USDC: reference custom data is unsupported");
        return result;
    }
    Item value(uint64_t rep,unsigned depth=0) {
        if (!charge() || depth>40 || ((rep>>56)&31)) return invalid("USDC: unsupported value flags or depth");
        if (array(rep)) return values(rep);
        if ((rep>>61)&1) return invalid("USDC: unexpected scalar compression");
        unsigned id=type(rep);
        if (id==VBlock) return layer.element("block");
        if (inlined(rep)) {
            uint8_t b[4];
            for (int i=0;i<4;i++) b[i]=rep>>(8*i);
            Cursor c={b,4};
            Item result=id==VDictionary ? layer.element("dictionary") : scalar(c,id,true);
            return c.p ? result : invalid("USDC: invalid inline value");
        }
        Cursor c=indirect(rep);
        Item result=ItemNull;
        if (id==VDictionary || id==VVariantSelections || id==VRelocates) result=dictionary(c,id,depth);
        else if (id==VPayload) result=arc(c,id);
        else if (id==VTimeSamples) return invalid("USDC: time samples are outside the static layer profile");
        else result=scalar(c,id);
        return c.p ? result : invalid("USDC: truncated field");
    }
    uint64_t find(Node* node,const char* key) {
        for (auto i=node->fields; i && *i!=UINT32_MAX && charge(); ++i)
            if (!strcmp(fields[*i].key,key)) return fields[*i].rep;
        return 0;
    }
    const char* type_name(Node* node) {
        uint64_t rep=find(node,"typeName");
        if (!rep) return "";
        if (!inlined(rep) || type(rep)!=VToken) { fail("USDC: expected type token"); return ""; }
        return token((uint32_t)rep);
    }
    Item declaration(Item parent,Node* node,bool connect,const char* op=nullptr) {
        const char* name=node->name;
        const char* decl=node->kind==Relationship ? "rel" : type_name(node);
        if (!*decl || strlen(name)>1024 || strlen(decl)>1024)
            return invalid("USDC: invalid declaration");
        char key[1033];
        size_t len=strlen(name);
        memcpy(key,name,len);
        memcpy(key+len,connect ? ".connect" : "",connect ? 9 : 1);
        Item result=field(parent,key,decl,op);
        if (payload(find(node,"custom"))) layer.attr(result,"custom",string("custom"));
        if (node->kind!=Relationship && payload(find(node,"variability"))==1)
            layer.attr(result,"variability",string("uniform"));
        return result;
    }
    Item edits(Item parent,Node* node,const char* key,uint64_t rep) {
        Cursor c=indirect(rep);
        unsigned flags=c.read(1),id=type(rep);
        if (flags&128 || (flags&1 && flags&~3u) || (node && id!=VPathList))
            return invalid("USDC: invalid list op");
        static const struct {unsigned bit; const char* op;} ops[]={
            {2,nullptr},{4,"add"},{32,"prepend"},{64,"append"},{8,"delete"},{16,"reorder"}};
        Item result=ItemNull;
        for (auto op:ops) {
            bool empty=flags==1 && op.bit==2;
            if (!empty && !(flags&op.bit)) continue;
            uint64_t n=empty?0:c.read();
            if (!charge(n)) return ItemNull;
            result=node ? declaration(parent,node,!strcmp(key,"connectionPaths"),op.op)
                        : field(parent,key,nullptr,op.op);
            bool single=n==1 && id!=VTokenList;
            auto list=builder.array();
            for (size_t i=0;i<n && !error;i++) {
                Item item=ItemNull;
                if (id==VPathList) item=path(c.index());
                else if (id==VReferenceList || id==VPayloadList) item=arc(c,id);
                else if (id==VTokenList || id==VStringList) item=scalar(c,id==VTokenList?VToken:VString);
                else return invalid("USDC: unsupported list op");
                if (single) set(result,item);
                else list.append(item);
            }
            if (!single) set(result,list.final());
        }
        if (!c.p || result.item==ItemNull.item) return invalid("USDC: invalid list op data");
        return result;
    }
    Item sublayers(Node* node,uint64_t rep) {
        Cursor c=indirect(rep);
        uint64_t n=c.read();
        uint64_t offsets=find(node,"subLayerOffsets");
        Cursor o=offsets ? indirect(offsets) : Cursor{};
        if (type(rep)!=VStringVector || !charge(n) ||
                (offsets && (type(offsets)!=VLayerOffsets || o.read()!=n)))
            return invalid("USDC: inconsistent sublayers");
        auto list=builder.array();
        for (size_t i=0;i<n && !error;i++) {
            Item arc=layer.element("arc");
            layer.attr(arc,"src",string(string_at(c.index())));
            if (offsets) layer_offset(arc,o);
            list.append(arc);
        }
        if (!c.p || (offsets && !o.p)) return invalid("USDC: truncated sublayers");
        return list.final();
    }
    void metadata(Item parent,Node* node) {
        for (auto i=node->fields; i && *i!=UINT32_MAX && charge(); ++i) {
            auto f=fields[*i];
            const char* k=f.key;
            if (!strcmp(k,"typeName") || !strcmp(k,"specifier") || !strcmp(k,"properties") ||
                    !strcmp(k,"primChildren") || !strcmp(k,"custom") || !strcmp(k,"variability") ||
                    !strcmp(k,"default") || !strcmp(k,"connectionPaths") || !strcmp(k,"targetPaths") ||
                    !strcmp(k,"variantSetChildren") || !strcmp(k,"variantChildren") ||
                    !strcmp(k,"subLayerOffsets")) continue;
            if (!strcmp(k,"inheritPaths")) k="inherits";
            else if (!strcmp(k,"variantSelection")) k="variants";
            else if (!strcmp(k,"variantSetNames")) k="variantSets";
            else if (!strcmp(k,"layerRelocates")) k="relocates";
            unsigned id=type(f.rep);
            if ((id>=VTokenList && id<=VReferenceList) || id==VPayloadList) edits(parent,nullptr,k,f.rep);
            else meta(parent,k,!strcmp(k,"subLayers") ? sublayers(node,f.rep) : value(f.rep));
        }
    }
    // Check the encoded storage against the declaration once per property.
    // Role names change interpretation, never lane width, rank or precision.
    static bool compatible(const char* decl,uint64_t rep) {
        unsigned id=type(rep);
        if (id==VBlock) return !array(rep);
        size_t len=strlen(decl);
        bool many=len>=2 && !strcmp(decl+len-2,"[]");
        if (many!=array(rep)) return false;
        if (many) len-=2;
        const char* storage=dtype(id);
        if (!*storage) return false;
        if (strlen(storage)==len && !memcmp(decl,storage,len)) return true;
        if (id==VMatrix4d) return len==7 && !memcmp(decl,"frame4d",7);
        if (id<VVec2d || id>VVec4i || len<3 || component(id)==VInt) return false;
        char lane=component(id)==VDouble ? 'd' : component(id)==VFloat ? 'f' : 'h';
        unsigned width=dimension(id);
        if (decl[len-1]!=lane || decl[len-2]!='0'+width) return false;
        len-=2;
        if (len==8 && !memcmp(decl,"texCoord",8)) return width==2 || width==3;
        if (len==5 && !memcmp(decl,"color",5)) return width==3 || width==4;
        return width==3 && ((len==5 && !memcmp(decl,"point",5)) ||
            (len==6 && (!memcmp(decl,"vector",6) || !memcmp(decl,"normal",6))));
    }
    void property(Item parent,Node* node) {
        uint64_t def=find(node,"default"),targets=find(node,"targetPaths"),connections=find(node,"connectionPaths");
        if ((def && !compatible(type_name(node),def)) || (targets && node->kind!=Relationship) ||
                (connections && node->kind!=Attribute)) {
            fail("USDC: property value disagrees with its declaration"); return;
        }
        Item prop=ItemNull;
        if (def || (!targets && !connections)) {
            prop=declaration(parent,node,false);
            if (def) set(prop,value(def));
        }
        if (targets) prop=edits(parent,node,"targetPaths",targets);
        if (connections) prop=edits(parent,node,"connectionPaths",connections);
        if (!error) metadata(prop,node);
    }
    // Variant paths share their owning prim with the set path, not a prim child.
    void variants(Item parent,Node* node) {
        const char* s=node->name;
        size_t len=strlen(s);
        if (len<4 || len>1024 || s[0]!='{' || strcmp(s+len-2,"=}")) { fail("USDC: bad variant set"); return; }
        char name[1025];
        memcpy(name,s+1,len-3); name[len-3]=0;
        Item set_name=string(name);
        for (Node* v=node->parent->first; v && charge(); v=v->next) {
            if (v->kind!=Variant || strncmp(v->name,s,len-1)) continue;
            size_t n=strlen(v->name);
            if (n<=len || n>1024 || v->name[n-1]!='}') { fail("USDC: bad variant"); return; }
            if (v->emitted) { fail("USDC: duplicate variant set"); return; }
            v->emitted=true;
            memcpy(name,v->name+len-1,n-len); name[n-len]=0;
            Item variant=layer.element("variant");
            layer.attr(variant,"set",set_name);
            layer.attr(variant,"name",string(name));
            layer.append(parent,variant);
            body(variant,v);
        }
    }
    // Spec order is a storage detail. Resolve each ordered child vector
    // against direct children before recursing, reusing one token index.
    Node** ordered(Node* node,const char* key,bool properties,size_t& n) {
        uint64_t rep=find(node,key);
        if (!rep) return nullptr;
        Cursor c=indirect(rep);
        uint64_t count=c.read();
        if (type(rep)!=VTokenVector || count>c.left/4 || !charge(count)) { fail("USDC: invalid child order"); return nullptr; }
        Node** result=alloc<Node*>(count);
        if (!result) return nullptr;
        for (Node* child=node->first; child; child=child->next)
            if (properties ? child->kind==Attribute || child->kind==Relationship : child->kind==Prim)
                by_name[child->name_id]=child;
        for (size_t i=0;i<count;i++) {
            uint32_t id=c.index();
            Node* child=id<token_count ? by_name[id] : nullptr;
            if (!child || child->parent!=node || child->emitted || child->property!=properties) {
                fail("USDC: inconsistent child vector"); return nullptr;
            }
            child->emitted=true;
            result[i]=child;
        }
        n=count;
        return result;
    }
    void body(Item parent,Node* node) {
        metadata(parent,node);
        size_t count=0;
        Node** children=ordered(node,"properties",true,count);
        for (size_t i=0;i<count && !error;i++) property(parent,children[i]);
        count=0;
        children=ordered(node,"primChildren",false,count);
        for (size_t i=0;i<count && !error;i++) {
            Node* child=children[i];
            uint64_t kind=payload(find(child,"specifier"));
            if (kind>2) { fail("USDC: bad specifier"); return; }
            Item prim=layer.element("spec");
            layer.attr(prim,"kind",string(kind==2 ? "class" : kind ? "over" : "def"));
            const char* schema=type_name(child);
            if (*schema) layer.attr(prim,"schema",string(schema));
            layer.attr(prim,"name",string(child->name));
            layer.append(parent,prim);
            body(prim,child);
        }
        for (Node* child=node->first; child && charge(); child=child->next) {
            if (child->kind==VariantSet) { child->emitted=true; variants(parent,child); }
            else if (child->kind!=Variant && !child->emitted) fail("USDC: unlisted or unsupported spec");
        }
    }
    bool decode(Item bytes,Item version,Item sections) {
        int64_t v;
        if (!pool || get_type_id(bytes)!=LMD_TYPE_BINARY ||
                !lambda_item_to_int64_exact(version,&v) || v<4 || v>15)
            return fail("USDC: invalid Crate arguments");
        minor=(int)v;
        source=bytes.get_binary();
        data={binary_data(source),binary_length(source)};
        ArrayReader rows=ArrayReader::fromItem(sections);
        if (rows.length()!=6 || data.left<88) return fail("USDC: missing tables");
        Table tables[6]={};
        for (int i=0;i<6;i++) {
            ArrayReader row=rows.get(i).asArray();
            if (row.length()!=2) return fail("USDC: invalid table");
            Item b=row.get(1).item();
            int64_t count;
            if (!lambda_item_to_int64_exact(row.get(0).item(),&count) || count<0 || count>8000000 ||
                    (get_type_id(b)!=LMD_TYPE_BINARY && !(i==1 && !count && get_type_id(b)==LMD_TYPE_NULL)))
                return fail("USDC: invalid table count or bytes");
            Cursor c=get_type_id(b)==LMD_TYPE_BINARY ?
                Cursor{binary_data(b.get_binary()),binary_length(b.get_binary())} : Cursor{data.p,0};
            tables[i]={(size_t)count,c};
        }
        if (!read_text(tables[0],tables[1]) || !read_paths(tables[4]) ||
                !read_specs(tables[2],tables[3],tables[5])) return fail("USDC: inconsistent structural tables");
        by_name=alloc<Node*>(token_count);
        if (!by_name) return false;
        body(layer.root,root);
        for (size_t i=0;i<path_count && !error;i++)
            if (paths[i].kind && paths+i!=root && !paths[i].emitted)
                return fail("USDC: disconnected spec");
        return !error;
    }
};
} // namespace

Item decode_usdc_layer(Input* destination,Item layout) {
    if (item_is_error(layout)) return layout;
    ArrayReader args=ArrayReader::fromItem(layout);
    int64_t length;
    if (args.length()!=4 || !lambda_item_to_int64_exact(args.get(3).item(),&length) || length<88)
        return err2it_or_error(err_create_heap(ERR_PARSE_ERROR,"USDC: invalid schema result",nullptr));
    Pool* scratch=pool_create();
    if (!scratch) return ItemError;
    Crate crate(destination,scratch);
    crate.layer.attr(crate.layer.root,"encoding",crate.layer.text("usdc"));
    crate.layer.attr(crate.layer.root,"byteLength",crate.builder.createInt(length));
    bool ok=crate.decode(args.get(0).item(),args.get(1).item(),args.get(2).item());
    // All names and values are destination-owned before the tables disappear.
    pool_destroy(scratch);
    return ok ? crate.layer.root : err2it_or_error(err_create_heap(ERR_PARSE_ERROR,crate.error,nullptr));
}

extern "C" Item fn_usdc_unpack(Item layout) {
    // Script results outlive the Input arena. Retain immutable array storage
    // when adopting the graph, and release the scratch tables immediately.
    Pool* pool=pool_create();
    Input* input=pool ? Input::create(pool) : nullptr;
    Item result=input ? decode_usdc_layer(input,layout) : ItemError;
    if (!item_is_error(result)) result=copy_parsed_value(result);
    if (pool) pool_destroy(pool);
    return result;
}
