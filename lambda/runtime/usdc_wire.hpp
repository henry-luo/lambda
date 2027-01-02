#pragma once
#include <stdint.h>
#include <string.h>

namespace usdc {
// Persistent wire IDs from OpenUSD sdf/crateDataTypes.h and SdfSpecType.
enum ValueType : unsigned {
    VBool=1, VUChar=2, VInt=3, VUInt=4, VInt64=5, VUInt64=6, VHalf=7, VFloat=8,
    VDouble=9, VString=10, VToken=11, VAssetPath=12, VMatrix2d=13, VMatrix3d=14,
    VMatrix4d=15, VQuatd=16, VVec2d=19, VVec2h=21, VVec4i=30, VDictionary=31,
    VTokenList=32, VStringList=33, VPathList=34, VReferenceList=35, VTokenVector=41, VSpecifier=42, VVariability=44,
    VVariantSelections=45, VTimeSamples=46, VPayload=47, VLayerOffsets=49,
    VStringVector=50, VBlock=51, VPayloadList=55, VTimeCode=56, VRelocates=58,
};
enum SpecType : unsigned {
    Attribute=1, Prim=6, PseudoRoot=7, Relationship=8, Variant=10, VariantSet=11,
};

struct Wire {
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
        if (decl[len-1]!=lane || decl[len-2]!=(char)('0'+width)) return false;
        len-=2;
        if (len==8 && !memcmp(decl,"texCoord",8)) return width==2 || width==3;
        if (len==5 && !memcmp(decl,"color",5)) return width==3 || width==4;
        return width==3 && ((len==5 && !memcmp(decl,"point",5)) ||
            (len==6 && (!memcmp(decl,"vector",6) || !memcmp(decl,"normal",6))));
    }
};
} // namespace usdc
