// Typed Math entries for ordinary and hosted JS callables (D7.2.2).
#include "../js_runtime_internal.hpp"
#include "js_mir_internal.h"

struct MathOperands {
    Item* values;
    int count;
    Item (*convert)(Item);
    MvpLmdProgram* program;

    Item number(int index) const {
        Item input = index < count ? values[index] : Item{.item = ITEM_JS_UNDEFINED};
        return values[count] = convert(input);
    }
};

template<Item (*operation)(Item)>
static Item math_boxed(const MathOperands& args) {
    JS_ASSIGN_OR_RETURN(value, args.number(0));
    return operation(value);
}

template<double (*operation)(double)>
static Item math_unary(const MathOperands& args) {
    JS_ASSIGN_OR_RETURN(value, args.number(0));
    return js_make_number(operation(js_get_number(value)));
}

static double math_imul(double first, double second) {
    uint32_t a = (uint32_t)js_to_int32(first), b = (uint32_t)js_to_int32(second);
    return (double)(int32_t)(a * b);
}

template<double (*operation)(double, double)>
static Item math_binary(const MathOperands& args) {
    JS_ASSIGN_OR_RETURN(left, args.number(0));
    // unbox before the right conversion reuses the result home.
    double first = js_get_number(left);
    JS_ASSIGN_OR_RETURN(right, args.number(1));
    return js_make_number(operation(first, js_get_number(right)));
}

static Item math_random(const MathOperands& args) {
    return args.program ? push_d(math_splitmix64(&args.program->random_state))
        : js_make_number((double)rand() / (double)RAND_MAX);
}

template<double (*operation)(double)>
static Item math_integral(const MathOperands& args) {
    JS_ASSIGN_OR_RETURN(value, args.number(0));
    double d = js_get_number(value);
    if (!isfinite(d) || d == 0.0) return js_make_number(d);
    double r = operation(d);
    if (r == 0.0 && d < 0.0) return js_make_number(-0.0);
    // bound before casting: finite doubles can exceed the integer domain.
    if (r >= -9007199254740991.0 && r <= 9007199254740991.0)
        return Item{.item = i2it((int64_t)r)};
    return js_make_number(r);
}

static Item math_js_round(const MathOperands& args) {
    JS_ASSIGN_OR_RETURN(value, args.number(0));
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_INT || type == LMD_TYPE_INT64) return value;
    double d = js_get_number(value);
    if (!isfinite(d) || d == 0.0 || fabs(d) >= 4503599627370496.0)
        return js_make_number(d);
    double lower = floor(d);
    // compare the fraction rather than rounding d + 0.5 prematurely.
    double rounded = d - lower < 0.5 ? lower : lower + 1.0;
    return js_make_number(rounded == 0.0 && d < 0.0 ? -0.0 : rounded);
}

template<bool minimum>
static Item math_extreme(const MathOperands& args) {
    double result = minimum ? INFINITY : -INFINITY;
    for (int i = 0; i < args.count; i++) {
        JS_ASSIGN_OR_RETURN(value, args.number(i));
        double d = js_get_number(value);
        result = minimum ? fn_min2_u(result, d) : fn_max2_u(result, d);
    }
    return js_make_number(result);
}

static Item math_js_sign(const MathOperands& args) {
    JS_ASSIGN_OR_RETURN(value, args.number(0));
    double d = js_get_number(value);
    if (isnan(d) || d == 0.0) return js_make_number(d);
    return Item{.item = i2it(d > 0 ? 1 : -1)};
}

static Item math_js_cbrt(const MathOperands& args) {
    JS_ASSIGN_OR_RETURN(value, args.number(0));
    double d = js_get_number(value), result = cbrt(d), integral = round(result);
    if (integral != 0.0 && fabs(result - integral) < 1e-14 && integral * integral * integral == d)
        result = integral;
    return js_make_number(result);
}

static Item math_js_hypot(const MathOperands& args) {
    double result = 0.0;
    bool infinite = false;
    for (int i = 0; i < args.count; i++) {
        JS_ASSIGN_OR_RETURN(value, args.number(i));
        double d = js_get_number(value);
        infinite |= isinf(d);
        // use the same scaled libc kernel as Lambda math_hypot, without an args.count cap.
        result = hypot(result, d);
    }
    // all conversions precede this decision: a later abrupt completion wins.
    return js_make_number(infinite ? INFINITY : result);
}

static Item math_js_clz32(const MathOperands& args) {
    JS_ASSIGN_OR_RETURN(value, args.number(0));
    uint32_t n = (uint32_t)js_to_int32(js_get_number(value));
    return js_make_number(n ? (double)__builtin_clz(n) : 32.0);
}

static Item math_js_fround(const MathOperands& args) {
    JS_ASSIGN_OR_RETURN(value, args.number(0));
    return js_make_number((double)(float)js_get_number(value));
}

template<Item (*operation)(const MathOperands&)>
static Item math_apply(Item* args, int count, MvpLmdProgram* program) {
    if constexpr (operation == math_random)
        return operation({NULL, 0, NULL, program});
    // either conversion can reenter. Keep the arguments and conversion result
    // in different exact slots until the operation completes (D6.3.3).
    RootSpan roots((size_t)count + 1);
    if (!roots.valid()) return ItemError;
    if (count) memcpy(roots.items(), args, count * sizeof(Item));
    return operation({roots.items(), count, program
        ? +[](Item v) { return mvp_lmd_primitive_to_number(v); } : js_to_number, program});
}

template<Item (*operation)(const MathOperands&)>
static Item math_hosted(Context*, MvpLmdProgram* program, Item* args,
        uint64_t count, Item, Item, Item) {
    return math_apply<operation>(args, (int)count, program);
}

// The catalog supplies both ABI entries from the same numeric kernel.
#define JS_BUILTIN_OWNER(...)
#define JS_BUILTIN_CONSTRUCTOR_TARGET(...)
#define JS_BUILTIN_METHOD(...)
#define JS_BUILTIN_GLOBAL(...)
#define JS_BUILTIN_ID(...)
#define JS_BUILTIN_MATH(id, body, operation) \
    Item body(Item, Item, Item* args, int count, uint64_t*) { \
        return math_apply<operation>(args, count, NULL); \
    }
#include "../js_builtin_catalog.def"

MvpLmdNativeEntry mvp_lmd_math_entry(int id) {
    static const MvpLmdNativeEntry entries[] = {
#define JS_BUILTIN_MATH(id, body, operation) math_hosted<operation>,
#include "../js_builtin_catalog.def"
    };
    static_assert(sizeof(entries) / sizeof(*entries) == JS_BUILTIN_MATH_LOG1P - JS_BUILTIN_MATH_ABS + 1);
    return id >= JS_BUILTIN_MATH_ABS && id <= JS_BUILTIN_MATH_LOG1P
        ? entries[id - JS_BUILTIN_MATH_ABS] : NULL;
}

#undef JS_BUILTIN_ID
#undef JS_BUILTIN_GLOBAL
#undef JS_BUILTIN_METHOD
#undef JS_BUILTIN_CONSTRUCTOR_TARGET
#undef JS_BUILTIN_OWNER
