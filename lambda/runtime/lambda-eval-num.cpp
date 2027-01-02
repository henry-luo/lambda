
#include "transpiler.hpp"
#include "lambda/core/lambda-decimal.hpp"
#include "lambda-number-runtime.hpp"
#include "lambda-error.h"
#include "lambda/io/mark_output_builder.hpp"
#include "lib/hashmap_helpers.h"
#include "lib/log.h"
#include "lib/memtrack.h"
#include "lib/math_utils.h"
#include "lib/path_str.h"
#include "lib/str.h"
#include "lib/strbuf.h"
#include "lib/url.h"
#include "../js/js_typed_array.h"
#include <stdarg.h>
#include <time.h>
#include <cstdlib>  // for abs function
#include <cmath>    // for pow function
#include <errno.h>  // for errno checking
#include <inttypes.h>  // for PRId64
#include <limits.h>

extern __thread EvalContext* context;

String* fn_strcat(String* left, String* right);

// Helper functions for decimal operations
// push_decimal, convert_to_decimal, cleanup_temp_decimal are now centralized in lambda-decimal.cpp

// Use decimal_add/sub/mul/div/mod/pow from lambda-decimal.hpp instead.

// decimal_is_zero is now in lambda-decimal.cpp

// runtime lists and arrays share LMD_TYPE_ARRAY, so one array predicate covers both.
#define IS_VECTOR_TYPE(t) ((t) == LMD_TYPE_ARRAY_NUM || (t) == LMD_TYPE_ARRAY || (t) == LMD_TYPE_RANGE)

#define IS_SCALAR_NUMERIC(t) (is_integer_type_id((TypeId)(t)) || is_float_type_id((TypeId)(t)) || \
                              (t) == LMD_TYPE_DECIMAL || \
                              (t) == LMD_TYPE_NUM_SIZED || (t) == LMD_TYPE_UINT64)

static bool complex_component_from_item(Item item, double* out) {
    if (!out) return false;
    switch (get_type_id(item)) {
    case LMD_TYPE_INT:
        *out = lambda_int_item_value(item);
        return true;
    case LMD_TYPE_FLOAT:
        *out = item.get_double();
        return true;
    case LMD_TYPE_NUM_SIZED:
        *out = item.get_num_sized_as_double();
        return true;
    default:
        return false;
    }
}

bool complex_components_from_item(Item item, double* real, double* imag) {
    if (!real || !imag) return false;
    if (get_type_id(item) == LMD_TYPE_COMPLEX) {
        Complex* value = item.get_complex();
        if (!value) return false;
        *real = value->real;
        *imag = value->imag;
        return true;
    }
    if (!complex_component_from_item(item, real)) return false;
    *imag = 0.0;
    return true;
}

Item complex_new(double real, double imag) {
    Complex* value = (Complex*)heap_calloc(sizeof(Complex), LMD_TYPE_COMPLEX);
    if (!value) return ItemError;
    __atomic_store_n(&g_complex_value_created, true, __ATOMIC_RELAXED);
    value->type_id = LMD_TYPE_COMPLEX;
    value->real = real;
    value->imag = imag;
    return {.item = (uint64_t)(uintptr_t)value};
}

static Item complex_binary(Item left, Item right, int operation) {
    double a, b, c, d;
    if (!complex_components_from_item(left, &a, &b) ||
            !complex_components_from_item(right, &c, &d)) {
        log_error("complex arithmetic requires int, f16, f32, float, or complex operands");
        return ItemError;
    }
    if (operation == OPERATOR_ADD) return complex_new(a + c, b + d);
    if (operation == OPERATOR_SUB) return complex_new(a - c, b - d);
    if (operation == OPERATOR_MUL) return complex_new(a * c - b * d, a * d + b * c);
    if (operation == OPERATOR_DIV) {
        // Scale by the dominant divisor component so finite inputs avoid a
        // needless c*c+d*d overflow before IEEE exceptional values propagate.
        if (fabs(c) >= fabs(d)) {
            double ratio = d / c;
            double denominator = c + d * ratio;
            return complex_new((a + b * ratio) / denominator,
                (b - a * ratio) / denominator);
        }
        double ratio = c / d;
        double denominator = d + c * ratio;
        return complex_new((a * ratio + b) / denominator,
            (b * ratio - a) / denominator);
    }
    return ItemError;
}

Item fn_complex1(Item item) {
    GUARD_ERROR1(item);
    if (get_type_id(item) == LMD_TYPE_COMPLEX) return item;
    double real;
    if (!complex_component_from_item(item, &real)) {
        log_error("complex() requires an int, f16, f32, or float component");
        return ItemError;
    }
    return complex_new(real, 0.0);
}

Item fn_complex2(Item real_item, Item imag_item) {
    GUARD_ERROR2(real_item, imag_item);
    double real, imag;
    if (!complex_component_from_item(real_item, &real) ||
            !complex_component_from_item(imag_item, &imag)) {
        log_error("complex() requires int, f16, f32, or float components");
        return ItemError;
    }
    return complex_new(real, imag);
}

Item fn_real(Item item) {
    GUARD_ERROR1(item);
    if (get_type_id(item) != LMD_TYPE_COMPLEX) return ItemError;
    Complex* value = item.get_complex();
    return value ? push_d(value->real) : ItemError;
}

Item fn_imag(Item item) {
    GUARD_ERROR1(item);
    if (get_type_id(item) != LMD_TYPE_COMPLEX) return ItemError;
    Complex* value = item.get_complex();
    return value ? push_d(value->imag) : ItemError;
}

Item fn_conj(Item item) {
    GUARD_ERROR1(item);
    if (get_type_id(item) != LMD_TYPE_COMPLEX) return ItemError;
    Complex* value = item.get_complex();
    return value ? complex_new(value->real, -value->imag) : ItemError;
}

Item fn_complex_sqrt(Item item) {
    double a, b;
    if (!complex_components_from_item(item, &a, &b)) return ItemError;
    double magnitude = hypot(a, b);
    double real = sqrt((magnitude + a) * 0.5);
    double imag = copysign(sqrt((magnitude - a) * 0.5), b);
    return complex_new(real, imag);
}

Item fn_complex_log(Item item) {
    double a, b;
    if (!complex_components_from_item(item, &a, &b)) return ItemError;
    return complex_new(log(hypot(a, b)), atan2(b, a));
}

Item fn_complex_exp(Item item) {
    double a, b;
    if (!complex_components_from_item(item, &a, &b)) return ItemError;
    double scale = exp(a);
    return complex_new(scale * cos(b), scale * sin(b));
}

Item fn_complex_sin(Item item) {
    double a, b;
    if (!complex_components_from_item(item, &a, &b)) return ItemError;
    return complex_new(sin(a) * cosh(b), cos(a) * sinh(b));
}

Item fn_complex_cos(Item item) {
    double a, b;
    if (!complex_components_from_item(item, &a, &b)) return ItemError;
    return complex_new(cos(a) * cosh(b), -sin(a) * sinh(b));
}

Item fn_complex_tan(Item item) {
    Item sine = fn_complex_sin(item);
    if (get_type_id(sine) == LMD_TYPE_ERROR) return sine;
    // Native numeric helpers root through the stable evaluator TLS.
    RootFrame roots(1);
    Rooted<Item> rooted_sine(roots, sine);
    Item cosine = fn_complex_cos(item);
    if (get_type_id(cosine) == LMD_TYPE_ERROR) return cosine;
    // cosine allocation may collect; keep the first intermediate off the native stack.
    return complex_binary(rooted_sine.get(), cosine, OPERATOR_DIV);
}

struct SizedIntegerValue {
    bool is_unsigned;
    int bits;
    uint64_t raw;
    int64_t sval;
};

enum SizedIntegerOp {
    SIZED_INTEGER_ADD,
    SIZED_INTEGER_SUB,
    SIZED_INTEGER_MUL,
    SIZED_INTEGER_DIV,
    SIZED_INTEGER_MOD,
};

enum SizedFloatOp {
    SIZED_FLOAT_ADD,
    SIZED_FLOAT_SUB,
    SIZED_FLOAT_MUL,
    SIZED_FLOAT_DIV,
};

enum SizedBitwiseOp {
    SIZED_BITWISE_AND,
    SIZED_BITWISE_OR,
    SIZED_BITWISE_XOR,
};

static inline uint64_t sized_mask(int bits) {
    return bits >= 64 ? UINT64_MAX : ((1ULL << bits) - 1ULL);
}

static inline int64_t int64_from_bits(uint64_t raw) {
    int64_t result;
    __builtin_memcpy(&result, &raw, sizeof(result));
    return result;
}

// C16: int arithmetic is TOTAL — a result of any magnitude stays an `int`
// rather than promoting to float. Rounding above 2^53 is the specified
// behaviour (correctly-rounded binary64), not a representation accident.
//
// The __int128 accumulator is kept because it makes the *in-band* case exact
// without a second rounding, but the pack itself goes through the double, so
// the interpreter and the JIT cannot disagree about where the boundary is.
static inline Item pack_compact_int(__int128 value) {
    return (Item){ .item = lambda_int_box_double((double)value) };
}

static double runtime_number_division_result(double left, double right,
        LambdaNumericOpFamily op);

// C16: `int div int` and `int % int` stay int, so a computed zero divisor
// yields the int domain's own poison instead of leaving for float. Truncation
// toward zero and the dividend-signed remainder are C14c's, unchanged.
static inline Item int_integral_division(double left, double right,
        LambdaNumericOpFamily op) {
    if (right == 0.0) {
        // `int` and `float` share one poison, so these are the ordinary IEEE
        // values -- produced by the arithmetic itself rather than named.
        if (left == 0.0) return (Item){ .item = lambda_int_box_double(0.0 / 0.0) };
        // `%` by zero is undefined rather than unbounded, so it is nan for
        // every dividend; only `div` carries the dividend's sign to infinity.
        if (op == LAMBDA_NUM_OP_MOD) {
            return (Item){ .item = lambda_int_box_double(0.0 / 0.0) };
        }
        return (Item){ .item = lambda_int_box_double(left / 0.0) };
    }
    // T21-4: both operands are in-band ints (|x| <= 2^53) whenever they came
    // from compact int Items, and there the machine remainder is exact and
    // agrees with fmod (truncation toward zero, dividend-signed) while costing
    // one instruction instead of a libm call. hashmap's `hash % hm.cap` spent
    // its top profile slot in fmod through this boxed path.
    if (left >= -9007199254740992.0 && left <= 9007199254740992.0 &&
            right >= -9007199254740992.0 && right <= 9007199254740992.0) {
        int64_t l = (int64_t)left, r = (int64_t)right;
        int64_t irem = l % r;
        int64_t ivalue = op == LAMBDA_NUM_OP_MOD ? irem : (l - irem) / r;
        return (Item){ .item = lambda_int_box_double((double)ivalue) };
    }
    // fmod is exact in IEEE, so `left - rem` is exactly divisible by `right`
    // and the quotient below involves no rounding: this is the *exact*
    // truncated quotient, not an approximation of one. Computing it as
    // trunc(left / right) instead would round the division first and could
    // land a hair over an integer boundary.
    double rem = fmod(left, right);
    double value = op == LAMBDA_NUM_OP_MOD ? rem : (left - rem) / right;
    return (Item){ .item = lambda_int_box_double(value) };
}

// C16/G0: `int` is the float64-representable integers and its ONE native
// representation is the IEEE double, so int arithmetic computes in binary64.
// Reading the operands as int64_t clamped every value above 2^63 -- `2^70 * 2`
// came back as 2^64 -- and the __int128 widening could not rescue it, because
// the operands were already truncated on the way in. Both the fast-path and
// general int arms call this so the two cannot drift.
static inline bool int_binary_arithmetic_double(double left, double right,
        LambdaNumericOpFamily op, Item* result) {
    switch (op) {
    case LAMBDA_NUM_OP_ADD:
        *result = (Item){ .item = lambda_int_box_double(left + right) }; return true;
    case LAMBDA_NUM_OP_SUB:
        *result = (Item){ .item = lambda_int_box_double(left - right) }; return true;
    case LAMBDA_NUM_OP_MUL:
        *result = (Item){ .item = lambda_int_box_double(left * right) }; return true;
    case LAMBDA_NUM_OP_IDIV:
    case LAMBDA_NUM_OP_MOD:
        *result = int_integral_division(left, right, op); return true;
    case LAMBDA_NUM_OP_TRUE_DIV:
        *result = push_d(runtime_number_division_result(left, right, op)); return true;
    default:
        return false;
    }
}

static bool read_sized_integer(Item item, TypeId type, SizedIntegerValue* out) {
    if (type == LMD_TYPE_NUM_SIZED) {
        NumSizedType st = item.get_num_type();
        out->is_unsigned = false;
        switch (st) {
        case NUM_INT8:
            out->bits = 8;  out->sval = item.get_i8();   out->raw = (uint8_t)out->sval;  return true;
        case NUM_INT16:
            out->bits = 16; out->sval = item.get_i16();  out->raw = (uint16_t)out->sval; return true;
        case NUM_INT32:
            out->bits = 32; out->sval = item.get_i32();  out->raw = (uint32_t)out->sval; return true;
        case NUM_UINT8:
            out->bits = 8;  out->is_unsigned = true; out->raw = item.get_u8();  out->sval = (int64_t)out->raw; return true;
        case NUM_UINT16:
            out->bits = 16; out->is_unsigned = true; out->raw = item.get_u16(); out->sval = (int64_t)out->raw; return true;
        case NUM_UINT32:
            out->bits = 32; out->is_unsigned = true; out->raw = item.get_u32(); out->sval = (int64_t)out->raw; return true;
        default:
            return false;
        }
    }
    if (type == LMD_TYPE_INT64) {
        out->is_unsigned = false;
        out->bits = 64;
        out->sval = item.get_int64();
        out->raw = (uint64_t)out->sval;
        return true;
    }
    if (type == LMD_TYPE_UINT64) {
        out->is_unsigned = true;
        out->bits = 64;
        out->raw = item.get_uint64();
        out->sval = int64_from_bits(out->raw);
        return true;
    }
    return false;
}

static void sized_integer_result_type(const SizedIntegerValue* a, const SizedIntegerValue* b,
        bool* is_unsigned, int* bits) {
    LambdaNumericKind left = lambda_numeric_sized_kind(a->is_unsigned, a->bits);
    LambdaNumericKind right = lambda_numeric_sized_kind(b->is_unsigned, b->bits);
    LambdaNumericDecision decision = lambda_numeric_classify(
        LAMBDA_NUM_OP_ADD, left, right);
    // read_sized_integer guarantees the classifier's sized-lane precondition.
    *is_unsigned = lambda_numeric_sized_is_unsigned(decision.result);
    *bits = lambda_numeric_sized_bits(decision.result);
}

static inline int64_t sized_signed_operand(const SizedIntegerValue* value, int bits) {
    uint64_t raw = value->is_unsigned ? value->raw : (uint64_t)value->sval;
    if (bits < 64) {
        uint64_t sign_bit = 1ULL << (bits - 1);
        raw &= sized_mask(bits);
        if (raw & sign_bit) raw |= ~sized_mask(bits);
    }
    return int64_from_bits(raw);
}

static inline uint64_t sized_operand_raw(const SizedIntegerValue* value) {
    return value->is_unsigned ? value->raw : (uint64_t)value->sval;
}

static Item pack_sized_integer(bool is_unsigned, int bits, uint64_t raw) {
    raw &= sized_mask(bits);
    if (is_unsigned) {
        switch (bits) {
        case 8:  return (Item){ .item = u8_to_item(raw) };
        case 16: return (Item){ .item = u16_to_item(raw) };
        case 32: return (Item){ .item = u32_to_item(raw) };
        default: return box_uint64_value(raw);
        }
    }
    switch (bits) {
    case 8:  return (Item){ .item = i8_to_item(raw) };
    case 16: return (Item){ .item = i16_to_item(raw) };
    case 32: return (Item){ .item = i32_to_item(raw) };
    default: return box_int64_value(int64_from_bits(raw));
    }
}

static bool sized_integer_arithmetic(Item item_a, TypeId type_a, Item item_b, TypeId type_b,
        SizedIntegerOp op, Item* result) {
    SizedIntegerValue a, b;
    if (!read_sized_integer(item_a, type_a, &a) || !read_sized_integer(item_b, type_b, &b)) {
        return false;
    }

    bool is_unsigned = false;
    int bits = 0;
    sized_integer_result_type(&a, &b, &is_unsigned, &bits);

    uint64_t raw = 0;
    uint64_t mask = sized_mask(bits);
    uint64_t raw_a = sized_operand_raw(&a);
    uint64_t raw_b = sized_operand_raw(&b);
    if (op == SIZED_INTEGER_ADD) {
        raw = raw_a + raw_b;
    } else if (op == SIZED_INTEGER_SUB) {
        raw = raw_a - raw_b;
    } else if (op == SIZED_INTEGER_MUL) {
        raw = raw_a * raw_b;
    } else if (is_unsigned) {
        uint64_t divisor = raw_b & mask;
        if (divisor == 0) {
            log_error("sized integer division by zero error");
            *result = ItemError;
            return true;
        }
        raw = (op == SIZED_INTEGER_DIV) ? ((raw_a & mask) / divisor) : ((raw_a & mask) % divisor);
    } else {
        int64_t dividend = sized_signed_operand(&a, bits);
        int64_t divisor = sized_signed_operand(&b, bits);
        if (divisor == 0) {
            log_error("sized integer division by zero error");
            *result = ItemError;
            return true;
        }
        if (bits == 64 && dividend == INT64_MIN && divisor == -1) {
            raw = (op == SIZED_INTEGER_DIV) ? (uint64_t)INT64_MIN : 0;
        } else {
            raw = (op == SIZED_INTEGER_DIV) ? (uint64_t)(dividend / divisor) : (uint64_t)(dividend % divisor);
        }
    }
    *result = pack_sized_integer(is_unsigned, bits, raw);
    return true;
}

static bool sized_float_arithmetic(Item item_a, TypeId type_a, Item item_b, TypeId type_b,
        SizedFloatOp op, Item* result) {
    if (type_a != LMD_TYPE_NUM_SIZED || type_b != LMD_TYPE_NUM_SIZED) return false;
    NumSizedType st_a = item_a.get_num_type();
    NumSizedType st_b = item_b.get_num_type();
    bool a_float = (st_a == NUM_FLOAT16 || st_a == NUM_FLOAT32);
    bool b_float = (st_b == NUM_FLOAT16 || st_b == NUM_FLOAT32);
    if (!a_float || !b_float) return false;

    double a = item_a.get_num_sized_as_double();
    double b = item_b.get_num_sized_as_double();
    double value = 0.0;
    if (op == SIZED_FLOAT_ADD) value = a + b;
    else if (op == SIZED_FLOAT_SUB) value = a - b;
    else if (op == SIZED_FLOAT_MUL) value = a * b;
    else value = a / b;

    // Mixed sized-float lanes keep the smallest explicit lane that contains both operands.
    *result = (st_a == NUM_FLOAT32 || st_b == NUM_FLOAT32)
        ? (Item){ .item = f32_to_item((float)value) }
        : (Item){ .item = f16_to_item((float)value) };
    return true;
}

static int64_t runtime_integral_as_int64(Item item, LambdaNumericKind kind) {
    switch (kind) {
    case LAMBDA_NUM_INT: return lambda_int_item_to_i64(item);
    case LAMBDA_NUM_I8: return item.get_i8();
    case LAMBDA_NUM_I16: return item.get_i16();
    case LAMBDA_NUM_I32: return item.get_i32();
    case LAMBDA_NUM_I64: return item.get_int64();
    case LAMBDA_NUM_U8: return item.get_u8();
    case LAMBDA_NUM_U16: return item.get_u16();
    case LAMBDA_NUM_U32: return item.get_u32();
    default: return 0;
    }
}

static double runtime_numeric_as_double(Item item, LambdaNumericKind kind) {
    switch (kind) {
    case LAMBDA_NUM_FLOAT: return item.get_double();
    case LAMBDA_NUM_F16: case LAMBDA_NUM_F32:
        return item.get_num_sized_as_double();
    case LAMBDA_NUM_U64:
        // u64 has its own case because it cannot round-trip through int64:
        // 2^64-1 would read back as -1. runtime_integral_as_int64 has no U64
        // arm at all and returns 0 for it, which silently dropped the operand
        // from every mixed u64/float operation once those started joining in
        // the float lane instead of decimal.
        return (double)item.get_uint64();
    default:
        return (double)runtime_integral_as_int64(item, kind);
    }
}

static Item runtime_numeric_to_integer(Item item, LambdaNumericKind kind) {
    switch (kind) {
    case LAMBDA_NUM_INTEGER:
        return item;
    case LAMBDA_NUM_U64:
        return bigint_from_uint64(item.get_uint64());
    case LAMBDA_NUM_I64:
        return bigint_from_int64(item.get_int64());
    case LAMBDA_NUM_INT: case LAMBDA_NUM_I8: case LAMBDA_NUM_I16:
    case LAMBDA_NUM_I32: case LAMBDA_NUM_U8: case LAMBDA_NUM_U16:
    case LAMBDA_NUM_U32:
        return bigint_from_int64(runtime_integral_as_int64(item, kind));
    default:
        return ItemError;
    }
}

static Item runtime_numeric_decimal_operand(Item item, LambdaNumericKind kind) {
    // Full-width sized integers enter the semantic tower through integer even
    // when the final common domain is decimal.  This avoids any binary64 or
    // signed-cast detour and makes small and large u64 values take one route.
    if (kind == LAMBDA_NUM_I64 || kind == LAMBDA_NUM_U64 ||
        kind == LAMBDA_NUM_INTEGER) {
        return runtime_numeric_to_integer(item, kind);
    }
    return item;
}

static Item apply_decimal_numeric(Item item_a, LambdaNumericKind kind_a,
        Item item_b, LambdaNumericKind kind_b, LambdaNumericKind result_kind,
        LambdaNumericOpFamily op) {
    RootFrame roots(2);
    Rooted<Item> rooted_a(roots, item_a);
    Rooted<Item> rooted_b(roots, item_b);

    Item converted_a = result_kind == LAMBDA_NUM_INTEGER ?
        runtime_numeric_to_integer(rooted_a.get(), kind_a) :
        runtime_numeric_decimal_operand(rooted_a.get(), kind_a);
    if (get_type_id(converted_a) == LMD_TYPE_ERROR) return ItemError;
    rooted_a.set(converted_a);

    Item converted_b = result_kind == LAMBDA_NUM_INTEGER ?
        runtime_numeric_to_integer(rooted_b.get(), kind_b) :
        runtime_numeric_decimal_operand(rooted_b.get(), kind_b);
    if (get_type_id(converted_b) == LMD_TYPE_ERROR) return ItemError;
    rooted_b.set(converted_b);

    switch (op) {
    case LAMBDA_NUM_OP_ADD: return decimal_add(rooted_a.get(), rooted_b.get());
    case LAMBDA_NUM_OP_SUB: return decimal_sub(rooted_a.get(), rooted_b.get());
    case LAMBDA_NUM_OP_MUL: return decimal_mul(rooted_a.get(), rooted_b.get());
    case LAMBDA_NUM_OP_TRUE_DIV: return decimal_div(rooted_a.get(), rooted_b.get());
    case LAMBDA_NUM_OP_IDIV: return decimal_idiv(rooted_a.get(), rooted_b.get());
    case LAMBDA_NUM_OP_MOD: return decimal_mod(rooted_a.get(), rooted_b.get());
    default: return ItemError;
    }
}

// proven decimal carriers skip vector/promotion classification, retaining the
// same rooted arithmetic, BigInt subtype and error/absence rules (S4.4, D6.3).
extern "C" Item lambda_decimal_binary(Item left, Item right, int64_t operation) {
    GUARD_ERROR2(left, right);
    TypeId left_type = get_type_id(left), right_type = get_type_id(right);
    if (left_type == LMD_TYPE_NULL || right_type == LMD_TYPE_NULL) return ItemNull;
    if (left_type != LMD_TYPE_DECIMAL || right_type != LMD_TYPE_DECIMAL) return ItemError;
    return apply_decimal_numeric(left, LAMBDA_NUM_DECIMAL, right, LAMBDA_NUM_DECIMAL,
        LAMBDA_NUM_DECIMAL, (LambdaNumericOpFamily)operation);
}

static double runtime_number_division_result(double left, double right,
        LambdaNumericOpFamily op) {
    if (op == LAMBDA_NUM_OP_TRUE_DIV) return left / right;
    if (op == LAMBDA_NUM_OP_IDIV) return trunc(left / right);
    if (op == LAMBDA_NUM_OP_MOD) {
        // C14c deliberately gives a computed zero remainder the same poison as
        // division, instead of C fmod's always-NaN result for a nonzero dividend.
        return right == 0.0 ? left / right : fmod(left, right);
    }
    return NAN;
}

static bool apply_classified_numeric(Item item_a, TypeId type_a,
        Item item_b, TypeId type_b, LambdaNumericOpFamily op, Item* result) {
    bool int_a = type_a == LMD_TYPE_INT;
    bool int_b = type_b == LMD_TYPE_INT;
    bool float_a = is_float_type_id(type_a);
    bool float_b = is_float_type_id(type_b);

    bool common_a = int_a || float_a;
    bool common_b = int_b || float_b;
    if (common_a && common_b) {
        LambdaNumericKind common_kind_a = int_a ? LAMBDA_NUM_INT : LAMBDA_NUM_FLOAT;
        LambdaNumericKind common_kind_b = int_b ? LAMBDA_NUM_INT : LAMBDA_NUM_FLOAT;
        LambdaNumericDecision common = lambda_numeric_classify(
            op, common_kind_a, common_kind_b);
        if (!common.valid) return false;

        // These are the classifier's most frequent closed result cells. Avoid
        // generalized sized/decimal conversion after the classifier has fixed
        // their domain, or boxed numeric loops pay promotion overhead per item.
        if (common.result == LAMBDA_NUM_FLOAT) {
            double left = int_a ? lambda_int_item_value(item_a) : item_a.get_double();
            double right = int_b ? lambda_int_item_value(item_b) : item_b.get_double();
            double value;
            if (op == LAMBDA_NUM_OP_ADD) value = left + right;
            else if (op == LAMBDA_NUM_OP_SUB) value = left - right;
            else if (op == LAMBDA_NUM_OP_MUL) value = left * right;
            else if (op == LAMBDA_NUM_OP_TRUE_DIV || op == LAMBDA_NUM_OP_IDIV ||
                    op == LAMBDA_NUM_OP_MOD) {
                value = runtime_number_division_result(left, right, op);
            }
            else return false;
            *result = push_d(value);
            return true;
        }
        if (common.result != LAMBDA_NUM_INT) return false;

        return int_binary_arithmetic_double(lambda_int_item_value(item_a),
            lambda_int_item_value(item_b), op, result);
    }

    LambdaNumericKind kind_a = lambda_numeric_kind_from_item_type(item_a, type_a);
    LambdaNumericKind kind_b = lambda_numeric_kind_from_item_type(item_b, type_b);
    if (kind_a == LAMBDA_NUM_INVALID || kind_b == LAMBDA_NUM_INVALID) return false;

    LambdaNumericDecision decision = lambda_numeric_classify(op, kind_a, kind_b);
    if (!decision.valid) return false;

    if (lambda_numeric_is_sized_integer(decision.result)) {
        SizedIntegerOp sized_op;
        if (op == LAMBDA_NUM_OP_ADD) sized_op = SIZED_INTEGER_ADD;
        else if (op == LAMBDA_NUM_OP_SUB) sized_op = SIZED_INTEGER_SUB;
        else if (op == LAMBDA_NUM_OP_MUL) sized_op = SIZED_INTEGER_MUL;
        else if (op == LAMBDA_NUM_OP_IDIV) sized_op = SIZED_INTEGER_DIV;
        else if (op == LAMBDA_NUM_OP_MOD) sized_op = SIZED_INTEGER_MOD;
        else return false;
        return sized_integer_arithmetic(item_a, type_a, item_b,
            type_b, sized_op, result);
    }

    if (lambda_numeric_is_sized_float(decision.result)) {
        SizedFloatOp sized_op = op == LAMBDA_NUM_OP_ADD ? SIZED_FLOAT_ADD :
            op == LAMBDA_NUM_OP_SUB ? SIZED_FLOAT_SUB :
            op == LAMBDA_NUM_OP_MUL ? SIZED_FLOAT_MUL : SIZED_FLOAT_DIV;
        return sized_float_arithmetic(item_a, type_a, item_b,
            type_b, sized_op, result);
    }

    if (decision.result == LAMBDA_NUM_INT) {
        return int_binary_arithmetic_double(
            runtime_numeric_as_double(item_a, kind_a),
            runtime_numeric_as_double(item_b, kind_b), op, result);
    }

    if (decision.result == LAMBDA_NUM_FLOAT) {
        double left = runtime_numeric_as_double(item_a, kind_a);
        double right = runtime_numeric_as_double(item_b, kind_b);
        double value;
        if (op == LAMBDA_NUM_OP_ADD) value = left + right;
        else if (op == LAMBDA_NUM_OP_SUB) value = left - right;
        else if (op == LAMBDA_NUM_OP_MUL) value = left * right;
        else if (op == LAMBDA_NUM_OP_TRUE_DIV || op == LAMBDA_NUM_OP_IDIV ||
                op == LAMBDA_NUM_OP_MOD) {
            value = runtime_number_division_result(left, right, op);
        }
        else return false;
        *result = push_d(value);
        return true;
    }

    if (decision.result == LAMBDA_NUM_INTEGER ||
        decision.result == LAMBDA_NUM_DECIMAL) {
        *result = apply_decimal_numeric(item_a, kind_a, item_b, kind_b,
            decision.result, op);
        return true;
    }
    return false;
}

static bool sized_integer_neg(Item item, TypeId type, Item* result) {
    SizedIntegerValue value;
    if (!read_sized_integer(item, type, &value)) return false;
    *result = pack_sized_integer(value.is_unsigned, value.bits, 0ULL - value.raw);
    return true;
}

struct BitwiseIntegerValue {
    SizedIntegerValue value;
    bool is_sized;
};

static bool read_bitwise_integer(Item item, BitwiseIntegerValue* out) {
    TypeId type = get_type_id(item);
    if (read_sized_integer(item, type, &out->value)) {
        out->is_sized = true;
        return true;
    }
    out->is_sized = false;
    out->value.is_unsigned = false;
    out->value.bits = 64;
    switch (type) {
    case LMD_TYPE_INT:
        out->value.sval = lambda_int_item_to_i64(item);
        out->value.raw = (uint64_t)out->value.sval;
        return true;
    case LMD_TYPE_INT64:
        out->value.sval = item.get_int64();
        out->value.raw = (uint64_t)out->value.sval;
        return true;
    default:
        return false;
    }
}

static bool sized_bitwise_binary(Item item_a, Item item_b, SizedBitwiseOp op, Item* result) {
    BitwiseIntegerValue a, b;
    if (!read_bitwise_integer(item_a, &a) || !read_bitwise_integer(item_b, &b)) return false;
    if (!a.is_sized && !b.is_sized) return false;

    bool is_unsigned = false;
    int bits = 0;
    if (a.is_sized && b.is_sized) {
        sized_integer_result_type(&a.value, &b.value, &is_unsigned, &bits);
    } else {
        SizedIntegerValue* sized_value = a.is_sized ? &a.value : &b.value;
        is_unsigned = sized_value->is_unsigned;
        bits = sized_value->bits;
    }

    uint64_t mask = sized_mask(bits);
    uint64_t raw_a = sized_operand_raw(&a.value) & mask;
    uint64_t raw_b = sized_operand_raw(&b.value) & mask;
    uint64_t raw = 0;
    if (op == SIZED_BITWISE_AND) raw = raw_a & raw_b;
    else if (op == SIZED_BITWISE_OR) raw = raw_a | raw_b;
    else raw = raw_a ^ raw_b;

    *result = pack_sized_integer(is_unsigned, bits, raw);
    return true;
}

static bool sized_bitwise_not(Item item, Item* result) {
    BitwiseIntegerValue value;
    if (!read_bitwise_integer(item, &value) || !value.is_sized) return false;
    uint64_t raw = ~sized_operand_raw(&value.value);
    *result = pack_sized_integer(value.value.is_unsigned, value.value.bits, raw);
    return true;
}

static bool sized_shift(Item item_a, Item item_b, bool shift_left, Item* result) {
    BitwiseIntegerValue a, b;
    if (!read_bitwise_integer(item_a, &a) || !a.is_sized) return false;
    if (!read_bitwise_integer(item_b, &b)) return false;

    int64_t count = b.value.sval;
    if (count < 0) {
        log_error("sized bitwise negative shift count");
        *result = ItemError;
        return true;
    }

    int bits = a.value.bits;
    uint64_t raw = 0;
    uint64_t mask = sized_mask(bits);
    if (shift_left) {
        raw = (count >= bits) ? 0 : ((sized_operand_raw(&a.value) & mask) << count);
    } else if (a.value.is_unsigned) {
        raw = (count >= bits) ? 0 : ((a.value.raw & mask) >> count);
    } else if (count >= bits) {
        raw = (sized_operand_raw(&a.value) & (1ULL << (bits - 1))) ? mask : 0;
    } else {
        int64_t signed_value = sized_signed_operand(&a.value, bits);
        raw = (uint64_t)(signed_value >> count);
    }

    *result = pack_sized_integer(a.value.is_unsigned, bits, raw);
    return true;
}

static bool apply_classified_bitwise(Item item_a, Item item_b,
        SizedBitwiseOp op, Item* result) {
    LambdaNumericKind kind_a = lambda_numeric_kind_from_item(item_a);
    LambdaNumericKind kind_b = lambda_numeric_kind_from_item(item_b);
    LambdaNumericDecision decision = lambda_numeric_classify(
        LAMBDA_NUM_OP_BITWISE, kind_a, kind_b);
    if (!decision.valid) return false;

    if (lambda_numeric_is_sized_integer(decision.result)) {
        return sized_bitwise_binary(item_a, item_b, op, result);
    }
    if (decision.result == LAMBDA_NUM_INT) {
        int64_t left = runtime_integral_as_int64(item_a, kind_a);
        int64_t right = runtime_integral_as_int64(item_b, kind_b);
        uint64_t raw = op == SIZED_BITWISE_AND ? (uint64_t)left & (uint64_t)right :
            op == SIZED_BITWISE_OR ? (uint64_t)left | (uint64_t)right :
                                     (uint64_t)left ^ (uint64_t)right;
        *result = pack_compact_int((__int128)int64_from_bits(raw));
        return true;
    }
    if (decision.result == LAMBDA_NUM_INTEGER) {
        RootFrame roots(2);
        Rooted<Item> left(roots, item_a);
        Rooted<Item> right(roots, item_b);
        left.set(runtime_numeric_to_integer(left.get(), kind_a));
        if (get_type_id(left.get()) == LMD_TYPE_ERROR) {
            *result = ItemError;
            return true;
        }
        right.set(runtime_numeric_to_integer(right.get(), kind_b));
        if (get_type_id(right.get()) == LMD_TYPE_ERROR) {
            *result = ItemError;
            return true;
        }
        *result = op == SIZED_BITWISE_AND ? bigint_bitwise_and(left.get(), right.get()) :
            op == SIZED_BITWISE_OR ? bigint_bitwise_or(left.get(), right.get()) :
                                    bigint_bitwise_xor(left.get(), right.get());
        return true;
    }
    return false;
}

static bool apply_classified_shift(Item item_a, Item item_b,
        bool shift_left, Item* result) {
    LambdaNumericKind kind_a = lambda_numeric_kind_from_item(item_a);
    LambdaNumericKind kind_b = lambda_numeric_kind_from_item(item_b);
    LambdaNumericDecision decision = lambda_numeric_classify(
        LAMBDA_NUM_OP_SHIFT, kind_a, kind_b);
    if (!decision.valid) return false;

    if (lambda_numeric_is_sized_integer(decision.result)) {
        return sized_shift(item_a, item_b, shift_left, result);
    }
    if (decision.result == LAMBDA_NUM_INT) {
        int64_t left = runtime_integral_as_int64(item_a, kind_a);
        int64_t count = runtime_integral_as_int64(item_b, kind_b);
        if (count < 0) {
            log_error("integer negative shift count");
            *result = ItemError;
            return true;
        }
        uint64_t raw = count >= 64 ? 0 : shift_left ?
            (uint64_t)left << count : (uint64_t)(left >> count);
        *result = pack_compact_int((__int128)int64_from_bits(raw));
        return true;
    }
    if (decision.result == LAMBDA_NUM_INTEGER) {
        RootFrame roots(2);
        Rooted<Item> left(roots, item_a);
        Rooted<Item> right(roots, item_b);
        left.set(runtime_numeric_to_integer(left.get(), kind_a));
        if (get_type_id(left.get()) == LMD_TYPE_ERROR) {
            *result = ItemError;
            return true;
        }
        right.set(runtime_numeric_to_integer(right.get(), kind_b));
        if (get_type_id(right.get()) == LMD_TYPE_ERROR) {
            *result = ItemError;
            return true;
        }
        *result = shift_left ? bigint_left_shift(left.get(), right.get()) :
                               bigint_right_shift(left.get(), right.get());
        return true;
    }
    return false;
}

// forward declarations for vector ops (defined in lambda-vector.cpp)
Item vec_add(Item a, Item b);
Item vec_sub(Item a, Item b);
Item vec_mul(Item a, Item b);
Item vec_div(Item a, Item b);
Item vec_idiv(Item a, Item b);
Item vec_mod(Item a, Item b);
Item vec_pow(Item a, Item b);

typedef Item (*NumericVectorBinaryFn)(Item left, Item right);

static Item fn_numeric_binary(Item item_a, Item item_b,
        LambdaNumericOpFamily numeric_op, int complex_op,
        NumericVectorBinaryFn vector_op, const char* name) {
    GUARD_ERROR2(item_a, item_b);
    TypeId type_a = get_type_id(item_a);
    TypeId type_b = get_type_id(item_b);

    // The classifier's two hottest closed cells, answered before the null,
    // complex, vector and classification probes: int (+,-,*) int stays int
    // with its saturation, float (+,-,*) float is the IEEE result. Both are
    // exactly what apply_classified_numeric computes for them.
    if (numeric_op == LAMBDA_NUM_OP_ADD || numeric_op == LAMBDA_NUM_OP_SUB ||
            numeric_op == LAMBDA_NUM_OP_MUL) {
        if (type_a == LMD_TYPE_FLOAT && type_b == LMD_TYPE_FLOAT) {
            double left = item_a.get_double();
            double right = item_b.get_double();
            return push_d(numeric_op == LAMBDA_NUM_OP_ADD ? left + right
                : numeric_op == LAMBDA_NUM_OP_SUB ? left - right : left * right);
        }
        if (type_a == LMD_TYPE_INT && type_b == LMD_TYPE_INT) {
            Item result;
            if (int_binary_arithmetic_double(lambda_int_item_value(item_a),
                    lambda_int_item_value(item_b), numeric_op, &result)) return result;
        }
    }

    if (type_a == LMD_TYPE_NULL || type_b == LMD_TYPE_NULL) return ItemNull;
    if (complex_op >= 0 &&
            (type_a == LMD_TYPE_COMPLEX || type_b == LMD_TYPE_COMPLEX)) {
        return complex_binary(item_a, item_b, complex_op);
    }
    if ((IS_SCALAR_NUMERIC(type_a) && IS_VECTOR_TYPE(type_b)) ||
        (IS_VECTOR_TYPE(type_a) && IS_SCALAR_NUMERIC(type_b)) ||
        (IS_VECTOR_TYPE(type_a) && IS_VECTOR_TYPE(type_b))) {
        return vector_op(item_a, item_b);
    }
    Item result;
    if (apply_classified_numeric(item_a, type_a, item_b, type_b,
            numeric_op, &result)) return result;
    log_error("unknown %s type: %d, %d", name, type_a, type_b);
    return ItemError;
}

enum NumericVectorUnaryOp {
    NUMERIC_VECTOR_ABS,
    NUMERIC_VECTOR_ROUND,
    NUMERIC_VECTOR_FLOOR,
    NUMERIC_VECTOR_CEIL,
    NUMERIC_VECTOR_TRUNC,
};

static Item numeric_vector_unary_float(Item item, NumericVectorUnaryOp op,
        const char* function_name) {
    int64_t length = vector_length(item);
    if (length < 0) return ItemError;

    RootFrame roots(2);
    Rooted<Item> rooted_source(roots, item);
    int64_t dimensions[LAMBDA_ARRAY_NUM_MAX_NDIM], strides[LAMBDA_ARRAY_NUM_MAX_NDIM];
    int rank = get_type_id(item) == LMD_TYPE_ARRAY_NUM ?
        array_num_get_shape_strides(item.array_num, dimensions, strides) : 0;
    // element-wise unary operations keep N-D geometry, including strided channel views.
    Rooted<ArrayNum*> rooted_result(roots, rank > 1 ?
        array_num_new_ndim(ELEM_FLOAT64, length, rank, dimensions) : array_float_new(length));
    if (!rooted_result.get()) return ItemError;
    for (int64_t i = 0; i < length; i++) {
        Item element = vector_get(rooted_source.get(), i);
        TypeId element_type = get_type_id(element);
        // This helper lowers results to one real float lane, so a complex value
        // must not reach it through the broad numeric predicate.
        if (element_type == LMD_TYPE_COMPLEX || !is_numeric_type_id(element_type)) {
            log_error("%s: non-numeric element at index %ld, type: %d",
                function_name, i, element_type);
            return ItemError;
        }
        double value = it2d(element);
        switch (op) {
        case NUMERIC_VECTOR_ABS: value = fabs(value); break;
        case NUMERIC_VECTOR_ROUND: value = round(value); break;
        case NUMERIC_VECTOR_FLOOR: value = floor(value); break;
        case NUMERIC_VECTOR_CEIL: value = ceil(value); break;
        case NUMERIC_VECTOR_TRUNC: value = trunc(value); break;
        }
        rooted_result.get()->float_items[i] = value;
    }
    // S7.10.5v3: sequence in, array out -- a list input gives an array
    return seq_finish_array({.array_num = rooted_result.get()});
}

// S10.2.4: an element entering an accumulating reduction (sum, prod, cumsum,
// cumprod). A narrow sized integer joins as `int`, so a u8 sum is 300 rather
// than a wrapped 44; i64/u64 keep their lane and every other number is itself.
Item lambda_reduction_element(Item element) {
    if (get_type_id(element) != LMD_TYPE_NUM_SIZED) return element;
    NumSizedType kind = element.get_num_type();
    if (kind == NUM_FLOAT16 || kind == NUM_FLOAT32) return element;
    return (Item){.item = i2it(element.get_num_sized_as_int64())};
}

// S10.2.4: an element entering a statistical reduction (avg, mean). Every
// bounded number (int, sized integers, sized floats) joins as `float`, the
// float accumulator NumPy, R and Julia use; integer and decimal stay exact.
Item lambda_statistic_element(Item element) {
    TypeId type = get_type_id(element);
    if (type != LMD_TYPE_INT && type != LMD_TYPE_INT64 &&
            type != LMD_TYPE_UINT64 && type != LMD_TYPE_NUM_SIZED) return element;
    double value = 0.0;
    return item_try_to_double(element, &value) ? push_d(value) : element;
}

Item fn_numeric_fold(Item item, int multiply, int skip_null, int statistic,
        int64_t* count_out) {
    GUARD_ERROR1(item);
    int64_t length = vector_length(item);
    if (length < 0) {
        bool numeric = IS_NUMERIC_ID(get_type_id(item));
        if (count_out) *count_out = numeric ? 1 : 0;
        if (!numeric) return ItemError;
        return statistic ? lambda_statistic_element(item) : lambda_reduction_element(item);
    }

    RootFrame roots(2);
    Rooted<Item> rooted_source(roots, item);
    Rooted<Item> accumulator(roots, ItemNull);
    int64_t count = 0;
    for (int64_t i = 0; i < length; i++) {
        Item element = vector_get(rooted_source.get(), i);
        TypeId element_type = get_type_id(element);
        if (element_type == LMD_TYPE_NULL) {
            if (skip_null) continue;
            if (count_out) *count_out = count;
            return ItemNull;
        }
        if (!multiply && element_type == LMD_TYPE_BOOL) {
            // Boolean masks are numeric counts for sum(); retain the established
            // mask-reduction contract while the fold shares scalar arithmetic.
            element = (Item){.item = i2it(element.bool_val ? 1 : 0)};
            element_type = LMD_TYPE_INT;
        }
        if (!IS_NUMERIC_ID(element_type)) {
            log_error("numeric fold: non-numeric element at index %ld", i);
            return ItemError;
        }
        element = statistic ? lambda_statistic_element(element) :
                              lambda_reduction_element(element);
        if (count == 0) {
            accumulator.set(element);
        } else {
            Item next = multiply ? fn_mul(accumulator.get(), element) :
                                   fn_add(accumulator.get(), element);
            if (get_type_id(next) == LMD_TYPE_ERROR) return ItemError;
            accumulator.set(next);
        }
        count++;
    }
    if (count_out) *count_out = count;
    return count == 0 ? (skip_null ? ItemNull :
        (multiply ? (Item){.item = i2it(1)} : (Item){.item = i2it(0)})) :
        accumulator.get();
}

Item fn_add(Item item_a, Item item_b) {
    return fn_numeric_binary(item_a, item_b, LAMBDA_NUM_OP_ADD,
        OPERATOR_ADD, vec_add, "add");
}

Item fn_mul(Item item_a, Item item_b) {
    return fn_numeric_binary(item_a, item_b, LAMBDA_NUM_OP_MUL,
        OPERATOR_MUL, vec_mul, "mul");
}

Item fn_sub(Item item_a, Item item_b) {
    return fn_numeric_binary(item_a, item_b, LAMBDA_NUM_OP_SUB,
        OPERATOR_SUB, vec_sub, "sub");
}

Item fn_div(Item item_a, Item item_b) {
    return fn_numeric_binary(item_a, item_b, LAMBDA_NUM_OP_TRUE_DIV,
        OPERATOR_DIV, vec_div, "div");
}

Item fn_idiv(Item item_a, Item item_b) {
    return fn_numeric_binary(item_a, item_b, LAMBDA_NUM_OP_IDIV,
        -1, vec_idiv, "idiv");
}

static Item int_pow_nonnegative(int64_t base, uint64_t exponent) {
    bool negative = base < 0 && (exponent & 1);
    uint64_t factor = base < 0 ? (uint64_t)-base : (uint64_t)base;
    uint64_t magnitude = 1;
    // check each product against the int53 band before multiplying.
    while (exponent) {
        if (exponent & 1) {
            if (factor && magnitude > INT53_MAX / factor)
                return (Item){.item = lambda_int_box_lane(negative ? INT_LANE_NEG_INF : INT_LANE_INF)};
            magnitude *= factor;
        }
        exponent >>= 1;
        if (!exponent) break;
        if (factor && factor > INT53_MAX / factor) {
            return (Item){.item = lambda_int_box_lane(negative ? INT_LANE_NEG_INF : INT_LANE_INF)};
        }
        factor *= factor;
    }
    return (Item){.item = i2it(negative ? -(int64_t)magnitude : (int64_t)magnitude)};
}

Item fn_pow(Item item_a, Item item_b) {
    GUARD_ERROR2(item_a, item_b);
    GUARD_NULL2(item_a, item_b);
    // Defensive check: verify items are valid before accessing
    // Check if the item union pointer fields are valid (not small integers that indicate corruption)
    uint64_t ptr_a = item_a.item;
    uint64_t ptr_b = item_b.item;
    if (ptr_a != 0 && ptr_a < 0x1000) {
        log_error("fn_pow: item_a has invalid/corrupt pointer value: 0x%llx", (unsigned long long)ptr_a);
        return ItemError;
    }
    if (ptr_b != 0 && ptr_b < 0x1000) {
        log_error("fn_pow: item_b has invalid/corrupt pointer value: 0x%llx", (unsigned long long)ptr_b);
        return ItemError;
    }

    TypeId type_a = get_type_id(item_a);  TypeId type_b = get_type_id(item_b);

    if (type_a == LMD_TYPE_COMPLEX || type_b == LMD_TYPE_COMPLEX) {
        double a, b, c, d;
        if (!complex_components_from_item(item_a, &a, &b) ||
                !complex_components_from_item(item_b, &c, &d)) return ItemError;
        double log_radius = log(hypot(a, b));
        double phase = atan2(b, a);
        double exponent_real = c * log_radius - d * phase;
        double exponent_imag = d * log_radius + c * phase;
        double scale = exp(exponent_real);
        return complex_new(scale * cos(exponent_imag), scale * sin(exponent_imag));
    }

    // vector operations
    if ((IS_SCALAR_NUMERIC(type_a) && IS_VECTOR_TYPE(type_b)) ||
        (IS_VECTOR_TYPE(type_a) && IS_SCALAR_NUMERIC(type_b)) ||
        (IS_VECTOR_TYPE(type_a) && IS_VECTOR_TYPE(type_b))) {
        return vec_pow(item_a, item_b);
    }

    LambdaNumericKind kind_a = lambda_numeric_kind_from_item(item_a);
    LambdaNumericKind kind_b = lambda_numeric_kind_from_item(item_b);
    if (kind_a == LAMBDA_NUM_INVALID || kind_b == LAMBDA_NUM_INVALID) {
        log_error("unknown pow types: %d, %d", type_a, type_b);
        return ItemError;
    }

    bool decimal_domain = kind_a == LAMBDA_NUM_INTEGER || kind_b == LAMBDA_NUM_INTEGER ||
        kind_a == LAMBDA_NUM_DECIMAL || kind_b == LAMBDA_NUM_DECIMAL ||
        kind_a == LAMBDA_NUM_I64 || kind_b == LAMBDA_NUM_I64 ||
        kind_a == LAMBDA_NUM_U64 || kind_b == LAMBDA_NUM_U64;
    if (decimal_domain) {
        RootFrame roots(2);
        Rooted<Item> rooted_a(roots, item_a);
        Rooted<Item> rooted_b(roots, item_b);
        rooted_a.set(runtime_numeric_decimal_operand(rooted_a.get(), kind_a));
        if (get_type_id(rooted_a.get()) == LMD_TYPE_ERROR) return ItemError;
        rooted_b.set(runtime_numeric_decimal_operand(rooted_b.get(), kind_b));
        if (get_type_id(rooted_b.get()) == LMD_TYPE_ERROR) return ItemError;
        return decimal_pow(rooted_a.get(), rooted_b.get());
    }

    double base = runtime_numeric_as_double(item_a, kind_a);
    double exponent = runtime_numeric_as_double(item_b, kind_b);
    if (kind_a == LAMBDA_NUM_INT && kind_b == LAMBDA_NUM_INT) {
        if (isfinite(base) && isfinite(exponent) && exponent >= 0) {
            return int_pow_nonnegative((int64_t)base, (uint64_t)exponent);
        }
        double value = pow(base, exponent);
        if (!isfinite(value) || value == trunc(value)) {
            return (Item){.item = lambda_int_box_double(value)};
        }
        return push_d(value);
    }
    return push_d(pow(base, exponent));
}

Item fn_mod(Item item_a, Item item_b) {
    return fn_numeric_binary(item_a, item_b, LAMBDA_NUM_OP_MOD,
        -1, vec_mod, "mod");
}

// Numeric system functions implementation

Item fn_abs(Item item) {
    GUARD_ERROR1(item);
    GUARD_NULL1(item);
    // abs() - absolute value of a number or element-wise for arrays
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_COMPLEX) {
        Complex* value = item.get_complex();
        return value ? push_d(hypot(value->real, value->imag)) : ItemError;
    }
    LambdaNumericKind kind = lambda_numeric_kind_from_item(item);
    if (lambda_numeric_is_sized_integer(kind)) {
        if (lambda_numeric_sized_is_unsigned(kind)) return item;
        int64_t value = runtime_integral_as_int64(item, kind);
        if (value >= 0) return item;
        Item result;
        return sized_integer_neg(item, type, &result) ? result : ItemError;
    }
    if (lambda_numeric_is_sized_float(kind)) {
        double value = fabs(item.get_num_sized_as_double());
        return kind == LAMBDA_NUM_F32 ?
            (Item){.item = f32_to_item((float)value)} :
            (Item){.item = f16_to_item((float)value)};
    }
    if (type == LMD_TYPE_INT) {
        int64_t val = lambda_int_item_to_i64(item);
        return (Item) { .item = i2it(val < 0 ? -val : val) };
    }
    else if (type == LMD_TYPE_INT64) {
        int64_t val = item.get_int64();
        return box_int64_value(val < 0 ? -val : val);
    }
    else if (type == LMD_TYPE_FLOAT) {
        double val = item.get_double();
        return push_d(fabs(val));
    }
    else if (IS_VECTOR_TYPE(type)) {
        return numeric_vector_unary_float(item, NUMERIC_VECTOR_ABS, "abs");
    }
    else if (type == LMD_TYPE_DECIMAL) {
        return decimal_abs(item);
    }
    else {
        log_error("abs not supported for type: %d", type);
        return ItemError;
    }
}

typedef Item (*NumericDecimalUnaryFn)(Item item);

static Item fn_numeric_rounding(Item item, NumericVectorUnaryOp vector_op,
        const char* name, double (*rounding_op)(double),
        NumericDecimalUnaryFn decimal_op) {
    GUARD_ERROR1(item);
    GUARD_NULL1(item);
    TypeId type = get_type_id(item);
    LambdaNumericKind kind = lambda_numeric_kind_from_item(item);
    if (kind == LAMBDA_NUM_INT || kind == LAMBDA_NUM_INTEGER ||
            lambda_numeric_is_sized_integer(kind)) {
        return item;
    }
    if (lambda_numeric_is_sized_float(kind)) {
        return push_d(rounding_op(item.get_num_sized_as_double()));
    }
    if (type == LMD_TYPE_FLOAT) {
        return push_d(rounding_op(item.get_double()));
    }
    if (IS_VECTOR_TYPE(type)) {
        return numeric_vector_unary_float(item, vector_op, name);
    }
    if (type == LMD_TYPE_DECIMAL) {
        return decimal_op(item);
    }
    log_debug("%s not supported for type: %d", name, type);
    return ItemError;
}

#define DEFINE_NUMERIC_ROUNDING(name, vector_op, rounding_op, decimal_op) \
    Item fn_##name(Item item) { return fn_numeric_rounding(item, vector_op, \
        #name, rounding_op, decimal_op); }
DEFINE_NUMERIC_ROUNDING(round, NUMERIC_VECTOR_ROUND, round, decimal_round)
DEFINE_NUMERIC_ROUNDING(floor, NUMERIC_VECTOR_FLOOR, floor, decimal_floor)
DEFINE_NUMERIC_ROUNDING(ceil, NUMERIC_VECTOR_CEIL, ceil, decimal_ceil)
// keep decimal truncation in the decimal domain instead of narrowing through double.
DEFINE_NUMERIC_ROUNDING(trunc, NUMERIC_VECTOR_TRUNC, trunc, decimal_trunc)
#undef DEFINE_NUMERIC_ROUNDING

static Item numeric_extreme_pair(Item left, Item right, bool minimum, bool* valid) {
    LambdaNumericComparison comparison = lambda_numeric_compare(left, right);
    if (!comparison.valid) {
        if (valid) *valid = false;
        return ItemError;
    }
    if (valid) *valid = true;

    LambdaNumericRuntimePart left_part;
    LambdaNumericRuntimePart right_part;
    bool left_simple = lambda_numeric_runtime_part(left, &left_part);
    bool right_simple = lambda_numeric_runtime_part(right, &right_part);
    bool left_float = left_simple && left_part.kind == LAMBDA_NUM_PART_FLOAT;
    bool right_float = right_simple && right_part.kind == LAMBDA_NUM_PART_FLOAT;
    if (comparison.unordered) {
        // Preserve the originating NaN and its sized-float payload when possible.
        return left_float && isnan(left_part.float_value) ? left : right;
    }

    if (comparison.order == 0 && (left_float || right_float)) {
        double left_value = left_float ? left_part.float_value : 0.0;
        double right_value = right_float ? right_part.float_value : 0.0;
        if (left_value == 0.0 && right_value == 0.0) {
            bool negative = minimum ? signbit(left_value) || signbit(right_value) :
                                      signbit(left_value) && signbit(right_value);
            if (left_float && signbit(left_value) == negative) return left;
            if (right_float && signbit(right_value) == negative) return right;
            // Mixed integer zero and -0 need a synthesized +0 for max.
            return push_d(negative ? -0.0 : 0.0);
        }
    }

    return minimum ? (comparison.order <= 0 ? left : right) :
                     (comparison.order >= 0 ? left : right);
}

static Item numeric_extreme_collection(Item item, bool minimum) {
    int64_t length = vector_length(item);
    if (length == 0) return ItemNull;
    if (length < 0) return IS_NUMERIC_ID(get_type_id(item)) ? item : ItemError;

    RootFrame roots(2);
    Rooted<Item> rooted_source(roots, item);
    Rooted<Item> selected(roots, vector_get(item, 0));
    if (get_type_id(selected.get()) == LMD_TYPE_NULL) return ItemNull;
    if (!IS_NUMERIC_ID(get_type_id(selected.get()))) return ItemError;

    for (int64_t i = 1; i < length; i++) {
        Item element = vector_get(rooted_source.get(), i);
        if (get_type_id(element) == LMD_TYPE_NULL) return ItemNull;
        bool valid = false;
        Item next = numeric_extreme_pair(selected.get(), element, minimum, &valid);
        if (!valid) return ItemError;
        selected.set(next);
    }
    return selected.get();
}

Item fn_min2(Item item_a, Item item_b) {
    GUARD_ERROR2(item_a, item_b);
    // ArrayNum in the first slot is the established min(arr, axis) overload.
    if (get_type_id(item_a) == LMD_TYPE_ARRAY_NUM) return fn_min_axis(item_a, item_b);
    GUARD_NULL2(item_a, item_b);  // S7.3.1: as min([a, null]) is null
    bool valid = false;
    Item result = numeric_extreme_pair(item_a, item_b, true, &valid);
    if (!valid) log_debug("min not supported for types: %d, %d",
        get_type_id(item_a), get_type_id(item_b));
    return valid ? result : ItemError;
}

Item fn_min1(Item item_a) {
    GUARD_ERROR1(item_a);
    if (is_text_type_id(get_type_id(item_a))) return item_a;
    return numeric_extreme_collection(item_a, true);
}

Item fn_max2(Item item_a, Item item_b) {
    GUARD_ERROR2(item_a, item_b);
    if (get_type_id(item_a) == LMD_TYPE_ARRAY_NUM) return fn_max_axis(item_a, item_b);
    GUARD_NULL2(item_a, item_b);  // S7.3.1: as max([a, null]) is null
    bool valid = false;
    Item result = numeric_extreme_pair(item_a, item_b, false, &valid);
    if (!valid) log_debug("max not supported for types: %d, %d",
        get_type_id(item_a), get_type_id(item_b));
    return valid ? result : ItemError;
}

Item fn_max1(Item item_a) {
    GUARD_ERROR1(item_a);
    if (is_text_type_id(get_type_id(item_a))) return item_a;
    return numeric_extreme_collection(item_a, false);
}

Item fn_sum(Item item) {
    int64_t count = 0;
    return fn_numeric_fold(item, 0, 0, 0, &count);
}

Item fn_avg_skip_null(Item item, bool skip_null) {
    int64_t count = 0;
    Item sum = fn_numeric_fold(item, 0, skip_null ? 1 : 0, 1, &count);
    if (get_type_id(sum) == LMD_TYPE_ERROR || get_type_id(sum) == LMD_TYPE_NULL) return sum;
    // the fold accumulated bounded numbers in float, so the mean is a float
    // for every machine lane (S10.2.4); integer/decimal inputs stay exact
    return count == 0 ? ItemNull : fn_div(sum, (Item){.item = i2it(count)});
}

Item fn_avg(Item item) {
    return fn_avg_skip_null(item, false);
}

Item fn_pos(Item item) {
    GUARD_ERROR1(item);
    GUARD_NULL1(item);
    // Unary + operator - return the item as-is for numeric types, or cast strings/symbols to numbers
    if (get_type_id(item) == LMD_TYPE_COMPLEX) {
        return item;
    }
    else if (get_type_id(item) == LMD_TYPE_INT) {
        return item;  // Already in correct format
    }
    else if (get_type_id(item) == LMD_TYPE_INT64) {
        return item;  // Already in correct format
    }
    else if (get_type_id(item) == LMD_TYPE_FLOAT) {
        return item;  // Already in correct format
    }
    else if (get_type_id(item) == LMD_TYPE_DECIMAL) {
        return item;  // For decimal, unary + returns the same value
    }
    else if (get_type_id(item) == LMD_TYPE_NUM_SIZED || get_type_id(item) == LMD_TYPE_UINT64) {
        return item;  // Already numeric
    }
    else if (is_text_type_id(get_type_id(item))) {
        // Cast string/symbol to number
        const char* chars = item.get_chars();
        uint32_t len = item.get_len();
        if (!chars || len == 0) {
            log_error("unary + error: empty string/symbol");
            return ItemError;
        }

        // Try to parse as integer first
        char* endptr;
        int64_t long_val = strtol(chars, &endptr, 10);

        // If entire string was consumed and no overflow, it's an integer
        if (*endptr == '\0' && endptr == chars + len) {
            return (Item) { .item = i2it(long_val) };
        }

        // Try to parse as float
        double double_val = strtod(chars, &endptr);
        if (*endptr == '\0' && endptr == chars + len) {
            return push_d(double_val);
        }

        // Not a valid number
        log_error("unary + error: cannot convert '%.*s' to number", (int)len, chars);
        return ItemError;
    }
    else {
        // For other types (bool, datetime, etc.), unary + is an error
        log_debug("unary + not supported for type: %d", get_type_id(item));
        return ItemError;
    }
}

Item fn_neg(Item item) {
    GUARD_ERROR1(item);
    GUARD_NULL1(item);
    // Unary - operator - negate numeric values or cast and negate strings/symbols
    if (get_type_id(item) == LMD_TYPE_COMPLEX) {
        Complex* value = item.get_complex();
        return value ? complex_new(-value->real, -value->imag) : ItemError;
    }
    else if (get_type_id(item) == LMD_TYPE_INT) {
        int64_t val = lambda_int_item_to_i64(item);
        return (Item) { .item = i2it(-val) };
    }
    else if (get_type_id(item) == LMD_TYPE_INT64) {
        Item sized_result;
        if (sized_integer_neg(item, LMD_TYPE_INT64, &sized_result)) return sized_result;
        return ItemError;
    }
    else if (get_type_id(item) == LMD_TYPE_FLOAT) {
        double val = item.get_double();
        return push_d(-val);
    }
    else if (get_type_id(item) == LMD_TYPE_DECIMAL) {
        return decimal_neg(item);
    }
    else if (get_type_id(item) == LMD_TYPE_NUM_SIZED) {
        NumSizedType st = item.get_num_type();
        if (st == NUM_FLOAT16 || st == NUM_FLOAT32) {
            return push_d(-item.get_num_sized_as_double());
        } else {
            Item sized_result;
            if (sized_integer_neg(item, LMD_TYPE_NUM_SIZED, &sized_result)) return sized_result;
            return ItemError;
        }
    }
    else if (get_type_id(item) == LMD_TYPE_UINT64) {
        Item sized_result;
        if (sized_integer_neg(item, LMD_TYPE_UINT64, &sized_result)) return sized_result;
        return ItemError;
    }
    else if (get_type_id(item) == LMD_TYPE_ARRAY_NUM ||
             get_type_id(item) == LMD_TYPE_ARRAY ||
             get_type_id(item) == LMD_TYPE_RANGE) {
        TypeId t = get_type_id(item);
        bool as_list = item_is_list(item);  // read before the result allocation
        int64_t len = (t == LMD_TYPE_ARRAY_NUM) ? item.array_num->length :
                      (t == LMD_TYPE_ARRAY) ? item.array->length :
                      item.range->length;
        if (len == 0) {
            ArrayNum* result = array_float_new(0);
            return { .array_num = result };
        }
        ArrayNum* result = array_float_new(len);
        for (int64_t i = 0; i < len; i++) {
            Item elem;
            if (t == LMD_TYPE_ARRAY_NUM) {
                ArrayNum* arr = item.array_num;
                ArrayNumElemType et = arr->get_elem_type();
                // a strided view's position `i` sits at its stride
                int64_t slot = array_num_element_offset(arr, i);
                if (et == ELEM_FLOAT64) {
                    result->float_items[i] = -arr->float_items[slot]; continue;
                }
                if (et == ELEM_INT) {
                    // ELEM_INT owns raw v5 lanes, so reading float_items would
                    // reinterpret their bits instead of converting the int value.
                    result->float_items[i] = -lambda_int_lane_to_double(arr->items[slot]); continue;
                }
                if (et == ELEM_INT64) {
                    result->float_items[i] = -(double)arr->items[slot]; continue;
                }
                // compact elements: fall through to generic via array_num_get
                elem = array_num_get(arr, i);
            } else if (t == LMD_TYPE_ARRAY) {
                elem = array_item_read(item.array, i);
            } else {
                elem = item.range->is_char
                    ? fn_chr((Item){.item = i2it(item.range->start + i)})
                    : (Item){ .item = i2it(item.range->start + i) };
            }
            TypeId et = get_type_id(elem);
            if (et == LMD_TYPE_INT) {
                result->float_items[i] = -lambda_int_item_value(elem);
            } else if (et == LMD_TYPE_INT64) {
                result->float_items[i] = -(double)elem.get_int64();
            } else if (et == LMD_TYPE_UINT64) {
                // u64 uses a distinct pointer-backed tag, so omitting it here
                // rejected a numeric lane that the scalar path already accepts.
                result->float_items[i] = -(double)elem.get_uint64();
            } else if (et == LMD_TYPE_NUM_SIZED) {
                result->float_items[i] = -elem.get_num_sized_as_double();
            } else if (et == LMD_TYPE_FLOAT) {
                result->float_items[i] = -elem.get_double();
            } else {
                log_error("neg: non-numeric element at index %ld, type: %d", i, et);
                return ItemError;
            }
        }
        // S2.5.7v2: unary minus is an operator, so it keeps the operand kind
        return seq_finish_kind({ .array_num = result }, as_list);
    }
    else if (is_text_type_id(get_type_id(item))) {
        // Cast string/symbol to number, then negate
        const char* chars = item.get_chars();
        uint32_t len = item.get_len();
        if (!chars || len == 0) {
            log_debug("unary - error: empty string/symbol");
            return ItemError;
        }

        // Try to parse as integer first
        char* endptr;
        int64_t long_val = strtol(chars, &endptr, 10);

        // If entire string was consumed and no overflow, it's an integer
        if (*endptr == '\0' && endptr == chars + len) {
            return (Item) { .item = i2it(-long_val) };
        }

        // Try to parse as float
        double double_val = strtod(chars, &endptr);
        if (*endptr == '\0' && endptr == chars + len) {
            return push_d(-double_val);
        }

        // Not a valid number
        log_debug("unary - error: cannot convert '%.*s' to number", (int)len, chars);
        return ItemError;
    }
    else {
        // For other types (bool, datetime, etc.), unary - is an error
        log_debug("unary - not supported for type: %d", get_type_id(item));
        return ItemError;
    }
}

static Item int_from_double(double dval) {
    // S4.1.6: truncate before the shared int53 saturation/poison boundary.
    return (Item){.item = lambda_int_box_double(trunc(dval))};
}

Item lambda_int_from_text(const char* chars, size_t len) {
    str_trim(&chars, &len);
    size_t sign = len && (chars[0] == '+' || chars[0] == '-') ? 1 : 0;
    if (len <= sign || str_span_digits(chars + sign, len - sign) != len - sign) {
        return runtime_error_item(ERR_TYPE_MISMATCH, "cannot convert value to int", NULL);
    }
    // validate the complete span before treating integer-parser overflow as
    // saturation; malformed suffixes and embedded NULs must still fail.
    int64_t value = 0;
    if (str_to_int64(chars, len, &value, NULL)) return int_from_double((double)value);
    return int_from_double(chars[0] == '-' ? -INFINITY : INFINITY);
}

Item fn_int(Item item) {
    GUARD_ERROR1(item);
    if (get_type_id(item) == LMD_TYPE_INT) {
        return item;
    }
    else if (get_type_id(item) == LMD_TYPE_INT64) {
        // in-band integers are exactly representable; wider magnitudes saturate.
        return int_from_double((double)item.get_int64());
    }
    else if (get_type_id(item) == LMD_TYPE_FLOAT) {
        return int_from_double(item.get_double());
    }
    else if (get_type_id(item) == LMD_TYPE_NUM_SIZED) {
        NumSizedType st = item.get_num_type();
        if (st == NUM_FLOAT16 || st == NUM_FLOAT32) {
            return int_from_double(item.get_num_sized_as_double());
        }
        return int_from_double((double)item.get_num_sized_as_int64());
    }
    else if (get_type_id(item) == LMD_TYPE_UINT64) {
        return int_from_double((double)item.get_uint64());
    }
    else if (get_type_id(item) == LMD_TYPE_DECIMAL) {
        // truncate in decimal space: binary64 rounding at the band edge could
        // turn 9007199254740991.9m into an out-of-band integer before truncation.
        int64_t result = 0;
        if (decimal_try_to_int64(item, &result)) return int_from_double((double)result);
        if (decimal_item_is_nan(item)) return int_from_double(NAN);
        int order = 0;
        if (decimal_cmp_items(item, (Item){.item = i2it(0)}, &order))
            return int_from_double(order < 0 ? -INFINITY : INFINITY);
        return runtime_error_item(ERR_TYPE_MISMATCH, "cannot convert value to int", NULL);
    }
    else if (is_text_type_id(get_type_id(item))) {
        return lambda_int_from_text(item.get_chars(), item.get_len());
    }
    else {
        log_debug("Cannot convert type %d to int", get_type_id(item));
        return runtime_error_item(ERR_TYPE_MISMATCH, "cannot convert value to int", NULL);
    }
}

Item fn_int64(Item item) {
    // box every successful full-width value so INT64_MAX remains a value.
    GUARD_ERROR1(item);
    if (get_type_id(item) == LMD_TYPE_INT) {
        return box_int64_value(lambda_int_item_to_i64(item));
    }
    else if (get_type_id(item) == LMD_TYPE_INT64) {
        return box_int64_value(item.get_int64());
    }
    else if (get_type_id(item) == LMD_TYPE_FLOAT) {
        double dval = item.get_double();
        if (!isfinite(dval) || dval < (double)INT64_MIN || dval >= 0x1p63) {
            log_debug("float value %g out of int64 range", dval);
            return ItemError;
        }
        return box_int64_value((int64_t)dval);
    }
    else if (get_type_id(item) == LMD_TYPE_NUM_SIZED) {
        NumSizedType st = item.get_num_type();
        if (st == NUM_FLOAT16 || st == NUM_FLOAT32) {
            double dval = item.get_num_sized_as_double();
            if (!isfinite(dval) || dval < (double)INT64_MIN || dval >= 0x1p63) {
                log_debug("sized float value %g out of int64 range", dval);
                return ItemError;
            }
            return box_int64_value((int64_t)dval);
        }
        return box_int64_value(item.get_num_sized_as_int64());
    }
    else if (get_type_id(item) == LMD_TYPE_UINT64) {
        return box_int64_value((int64_t)item.get_uint64());
    }
    else if (get_type_id(item) == LMD_TYPE_DECIMAL) {
        int64_t value = 0;
        return decimal_try_to_int64(item, &value) ? box_int64_value(value) : ItemError;
    }
    else if (is_text_type_id(get_type_id(item))) {
        const char* chars = item.get_chars();
        uint32_t len = item.get_len();
        if (!chars || len == 0) {
            return ItemError;
        }
        char* endptr;
        errno = 0;  // clear errno before calling strtoll
        int64_t val = strtoll(chars, &endptr, 10);
        if (endptr == chars) {
            log_debug("Cannot convert string '%s' to int64", chars);
            return ItemError;
        }
        if (errno == ERANGE) {
            log_debug("String value '%s' out of int64 range", chars);
            return ItemError;
        }
        return box_int64_value(val);
    }
    log_debug("Cannot convert type %d to int64", get_type_id(item));
    return ItemError;
}

// Constructor functions for type conversion

Item fn_decimal(Item item) {
    GUARD_ERROR1(item);
    // Convert item to decimal type using centralized decimal API
    if (get_type_id(item) == LMD_TYPE_DECIMAL) {
        return item;  // Already a decimal
    }
    else if (get_type_id(item) == LMD_TYPE_INT) {
        return decimal_from_int64(lambda_int_item_to_i64(item));
    }
    else if (get_type_id(item) == LMD_TYPE_INT64) {
        return decimal_from_int64(item.get_int64());
    }
    else if (get_type_id(item) == LMD_TYPE_FLOAT) {
        return decimal_from_double(item.get_double());
    }
    else if (get_type_id(item) == LMD_TYPE_NUM_SIZED) {
        NumSizedType st = item.get_num_type();
        if (st == NUM_FLOAT16 || st == NUM_FLOAT32) {
            return decimal_from_double(item.get_num_sized_as_double());
        }
        return decimal_from_int64(item.get_num_sized_as_int64());
    }
    else if (get_type_id(item) == LMD_TYPE_UINT64) {
        return decimal_from_uint64(item.get_uint64());
    }
    else if (is_text_type_id(get_type_id(item))) {
        const char* chars = item.get_chars();
        uint32_t len = item.get_len();
        if (!chars || len == 0) {
            log_debug("Cannot convert empty string/symbol to decimal");
            return ItemError;
        }
        // decimal_from_string needs null-terminated string
        char* null_term_str = mem_dup_n(chars, len, MEM_CAT_EVAL);
        if (!null_term_str) {
            log_debug("Failed to allocate string buffer");
            return ItemError;
        }
        Item result = decimal_from_string(null_term_str);
        mem_free(null_term_str);
        return result;
    }
    else {
        log_debug("Cannot convert type %d to decimal", get_type_id(item));
        return ItemError;
    }
}

static int format_native_numeric_scalar(Item item, char* buffer, size_t capacity) {
    TypeId type = get_type_id(item);
    switch (type) {
    case LMD_TYPE_INT: {
        // C16: the int domain reaches past 2^63, so an i64 conversion clamps --
        // `string(2^70)` came back as INT64_MAX. Render from the native double:
        // exact below 2^53, and %.0f prints a double's exact integer value above
        // it. (Poison cannot reach here; callers screen it first.)
        double v = lambda_int_item_value(item);
        if (v >= (double)INT53_MIN && v <= (double)INT53_MAX) {
            return snprintf(buffer, capacity, "%lld", (long long)v);
        }
        return snprintf(buffer, capacity, "%.0f", v);
    }
    case LMD_TYPE_INT64:
        return snprintf(buffer, capacity, "%" PRId64, item.get_int64());
    case LMD_TYPE_UINT64:
        return snprintf(buffer, capacity, "%" PRIu64, item.get_uint64());
    case LMD_TYPE_FLOAT:
        return snprintf(buffer, capacity, "%.17g", item.get_double());
    default:
        return -1;
    }
}

Item fn_binary(Item item) {
    GUARD_ERROR1(item);
    RootFrame argument_roots(1);
    Rooted<Item> held_argument(argument_roots, item);
    TypeId type_id = get_type_id(item);
    if (type_id == LMD_TYPE_BINARY) {
        return item.get_len() ? item : ItemNull;
    }
    const char* bytes = nullptr;
    size_t size = 0;
    if (virtual_output_bytes(item, &bytes, &size)) {
        RootFrame roots(1);
        Rooted<Item> source(roots, item);
        return heap_binary_value_from_bytes(bytes, size);
    }
    if (type_id == LMD_TYPE_STRING || type_id == LMD_TYPE_SYMBOL) {
        const char* chars = item.get_chars();
        uint32_t len = item.get_len();
        if (!chars) {
            log_debug("fn_binary: cannot convert null text to binary");
            return ItemError;
        }
        return heap_binary_value_from_bytes(chars, len);
    }
    if (type_id == LMD_TYPE_INT || type_id == LMD_TYPE_INT64 ||
        type_id == LMD_TYPE_UINT64 || type_id == LMD_TYPE_FLOAT) {
        char buf[64];
        int len = format_native_numeric_scalar(item, buf, sizeof(buf));
        if (len < 0 || len >= (int)sizeof(buf)) return ItemError;
        return heap_binary_value_from_bytes(buf, (size_t)len);
    }
    if (js_is_typed_array(item)) {
        return binary_from_typed_array(js_get_typed_array_ptr(item.map));
    }
    if (js_is_dataview(item)) {
        return binary_from_dataview(js_get_dataview_ptr(item));
    }
    if (type_id == LMD_TYPE_ARRAY || type_id == LMD_TYPE_ARRAY_NUM) {
        RootFrame roots(1);
        Rooted<Item> source(roots, item);
        int64_t length = fn_len(item);
        if (length == 0) return ItemNull; // S2.2.2v2: binary is a solid type.
        char* bytes = (char*)mem_alloc(length > 0 ? (size_t)length : 1, MEM_CAT_TEMP);
        if (!bytes) return ItemError;
        for (int64_t i = 0; i < length; i++) {
            Item value = item_at(source.get(), i);
            int64_t byte = -1;
            if (!lambda_item_to_int64_exact(value, &byte) || byte < 0 || byte > 255) {
                mem_free(bytes);
                set_runtime_error(ERR_TYPE_MISMATCH, "binary: array items must be integers in [0,255]");
                return ItemError;
            }
            bytes[i] = (char)(uint8_t)byte;
        }
        // copy once after validation; byte arrays never pass through a text encoding.
        Item result = heap_binary_value_from_bytes(bytes, (size_t)length);
        mem_free(bytes);
        return result;
    }
    log_debug("fn_binary: cannot convert type %d", type_id);
    return ItemError;
}

extern "C" Symbol* fn_symbol(Item item) {
    // Convert item to symbol type
    if (get_type_id(item) == LMD_TYPE_ERROR) {
        log_debug("fn_symbol: error item received");
        return NULL;
    }
    if (get_type_id(item) == LMD_TYPE_SYMBOL) {
        return item.get_safe_symbol();  // Already a symbol
    }
    else if (get_type_id(item) == LMD_TYPE_STRING) {
        // Convert string to symbol
        String* str = item.get_safe_string();
        if (!str) {
            log_debug("Cannot convert null string to symbol");
            return NULL;
        }

        Symbol* sym = heap_create_symbol(str->chars, str->len);
        if (!sym) {
            log_debug("Failed to allocate symbol");
            return NULL;
        }

        return sym;
    }
    else if (get_type_id(item) == LMD_TYPE_INT ||
             get_type_id(item) == LMD_TYPE_INT64 ||
             get_type_id(item) == LMD_TYPE_UINT64 ||
             get_type_id(item) == LMD_TYPE_FLOAT) {
        // Numeric-to-text conversion is shared with binary() so signed and
        // unsigned 64-bit carriers cannot drift again.
        char buf[64];
        int len = format_native_numeric_scalar(item, buf, sizeof(buf));
        if (len < 0 || len >= (int)sizeof(buf)) {
            log_debug("Failed to convert numeric value to symbol");
            return NULL;
        }

        Symbol* sym = heap_create_symbol(buf, len);
        if (!sym) {
            log_debug("Failed to allocate symbol");
            return NULL;
        }

        return sym;
    }
    else {
        log_debug("Cannot convert type %d to symbol", get_type_id(item));
        return NULL;
    }
}

struct NamespaceTargetEntry {
    const char* spelling;
    Target* target;
};

HASHMAP_DEFINE_CSTRKEY(namespace_targets, NamespaceTargetEntry, spelling,
    hashmap_hash_cstr, hashmap_compare_cstr)

static Target* symbol_target(Item url_item) {
    TypeId tid = get_type_id(url_item);
    const char* spelling = is_text_type_id(tid) ? url_item.get_chars() : nullptr;
    HashMap* targets = nullptr;
    // Absolute URLs resolve independently of the working directory. Keep
    // relative spellings on the resolver path so a cwd change stays visible.
    if (spelling && url_is_absolute_url(spelling)
#ifdef _WIN32
        && !path_str_win32_is_absolute(spelling)
#endif
    ) {
        HashMap*& cache = context->heap->namespace_targets;
        if (!cache) cache = namespace_targets_new(0);
        targets = cache;
        NamespaceTargetEntry key = {spelling, nullptr};
        if (targets) {
            const auto* found = (const NamespaceTargetEntry*)hashmap_get(targets, &key);
            if (found) return found->target;
        }
    }

    Target* target = item_to_target(url_item.item, nullptr);
    if (!target) return nullptr;
    // Namespace identity outlives transient URI/name operands (D5.6.1).
    if (target->original) target->original = pool_strdup(context->pool, target->original);
    if (target->type == TARGET_TYPE_PATH) target->path = path_clone(context->pool, target->path);
    if (!pool_add_cleanup(context->pool, target_cleanup, target)) {
        target_free(target);
        return nullptr;
    }
    if (targets && target->original) {
        NamespaceTargetEntry entry = {target->original, target};
        hashmap_set(targets, &entry);
    }
    return target;
}

// parsed names share runtime-owned targets, including their lexical prefix hints.
extern "C" Target* runtime_copy_namespace(Target* source) {
    if (!source) return nullptr;
    HashMap*& cache = context->heap->namespace_targets;
    if (!cache) cache = namespace_targets_new(0);
    if (!cache) return nullptr;
    StrBuf* key = strbuf_new();
    if (!key) return nullptr;
    const char* prefix = source->name_prefix ? source->name_prefix : "";
    strbuf_append_format(key, "%zu:%s%zu:%s:%u", strlen(source->original), source->original,
        strlen(prefix), prefix, (unsigned char)source->name_separator);
    NamespaceTargetEntry query = {key->str, nullptr};
    const auto* found = (const NamespaceTargetEntry*)hashmap_get(cache, &query);
    Target* target = found ? found->target : nullptr;
    if (!target) {
        Input* tree = runtime_shape_tree();
        target = tree ? namespace_target(tree->pool, tree->name_pool, source->original,
            source->name_prefix, source->name_separator) : nullptr;
        const char* spelling = target ? pool_strdup(tree->pool, key->str) : nullptr;
        if (spelling) {
            NamespaceTargetEntry entry = {spelling, target};
            hashmap_set(cache, &entry);
        } else target = nullptr;
    }
    strbuf_free(key);
    return target;
}

// symbol(name, url) - create a namespaced symbol
// name: string or symbol - the local name
// url: string or symbol - the namespace URL
// fn_symbol2 - create namespaced symbol from name and URL
// The MIR import metadata and native declaration must match this C ABI.
extern "C" Item fn_symbol2(Item name_item, Item url_item) {
    GUARD_ERROR2(name_item, url_item);
    RootFrame roots(2);
    Rooted<Item> rooted_name(roots, name_item), rooted_url(roots, url_item);

    // extract name string
    size_t name_len = 0;

    if (get_type_id(name_item) == LMD_TYPE_STRING) {
        String* str = name_item.get_safe_string();
        if (!str) {
            log_error("fn_symbol2: null name string");
            return ItemError;
        }
        name_len = str->len;
    }
    else if (get_type_id(name_item) == LMD_TYPE_SYMBOL) {
        Symbol* sym = name_item.get_safe_symbol();
        if (!sym) {
            log_error("fn_symbol2: null name symbol");
            return ItemError;
        }
        name_len = sym->len;
    }
    else {
        log_error("fn_symbol2: name must be string or symbol, got type %d", get_type_id(name_item));
        return ItemError;
    }

    Target* ns_target = symbol_target(rooted_url.get());
    if (!ns_target) {
        log_error("fn_symbol2: failed to convert url to Target");
        return ItemError;
    }

    // create namespaced symbol
    Symbol* sym = (Symbol*)heap_alloc(sizeof(Symbol) + name_len + 1, LMD_TYPE_SYMBOL);
    if (!sym) {
        log_error("fn_symbol2: failed to allocate symbol");
        return ItemError;
    }

    sym->len = name_len;
    sym->kind = SYMBOL_LAMBDA_NAME;
    sym->ns = ns_target;
    str_copy(sym->chars, name_len + 1, rooted_name.get().get_chars(), name_len);


    return (Item) { .item = y2it(sym) };
}

Item fn_float(Item item) {
    GUARD_ERROR1(item);
    // Convert item to float type
    if (get_type_id(item) == LMD_TYPE_COMPLEX) {
        log_error("float() cannot discard a complex imaginary component; use real()");
        return ItemError;
    }
    else if (get_type_id(item) == LMD_TYPE_FLOAT) {
        return item;  // Already a float
    }
    else if (get_type_id(item) == LMD_TYPE_INT) {
        int64_t int_val = lambda_int_item_to_i64(item);
        return push_d((double)int_val);
    }
    else if (get_type_id(item) == LMD_TYPE_INT64) {
        int64_t int_val = item.get_int64();
        return push_d((double)int_val);
    }
    else if (get_type_id(item) == LMD_TYPE_NUM_SIZED) {
        return push_d(item.get_num_sized_as_double());
    }
    else if (get_type_id(item) == LMD_TYPE_UINT64) {
        return push_d((double)item.get_uint64());
    }
    else if (get_type_id(item) == LMD_TYPE_DECIMAL) {
        double dval = 0.0;
        if (!decimal_try_to_double(item, &dval)) return ItemError;
        return push_d(dval);
    }
    else if (is_text_type_id(get_type_id(item))) {
        const char* chars = item.get_chars();
        uint32_t len = item.get_len();
        if (!chars || len == 0) {
            log_debug("Empty string/symbol cannot be converted to float");
            return ItemError;
        }

        // Create a null-terminated copy of the string
        char* buf = mem_dup_n(chars, len, MEM_CAT_EVAL);
        if (!buf) {
            log_debug("Failed to allocate buffer for string conversion");
            return ItemError;
        }

        // Remove any commas from the string
        char* p = buf;
        char* q = buf;
        while (*p) {
            if (*p != ',') {
                *q++ = *p;
            }
            p++;
        }
        *q = '\0';

        char* endptr;
        errno = 0;
        double val = strtod(buf, &endptr);
        int saved_errno = errno;
        bool fully_parsed = (*endptr == '\0');
        mem_free(buf);

        if (saved_errno != 0 || !fully_parsed) {
            log_debug("Cannot convert string to float: %.*s", (int)len, chars);
            return ItemError;
        }

        return push_d(val);
    }
    else {
        log_debug("Cannot convert type %d to float", get_type_id(item));
        return ItemError;
    }
}
// ============================================================================
// UNBOXED SYSTEM FUNCTIONS (fn_*_u)
// These are native C implementations that bypass Item boxing overhead.
// They are called directly when types are known at compile time.
// ============================================================================

// --- Math functions (double → double) ---

// Note: sin, cos, tan, sqrt, log, log10, exp, fabs, floor, ceil, round
// are already handled by the generated MIR call path. We don't need wrappers
// for those.

// Power function: native double version
extern "C" double fn_pow_u(double base, double exponent) {
    return pow(base, exponent);
}

// Min/max for two doubles
extern "C" double fn_min2_u(double a, double b) {
    return math_min_double(a, b);
}

extern "C" double fn_max2_u(double a, double b) {
    return math_max_double(a, b);
}

// --- Integer operations ---


// Float absolute value (alternative to fabs)
extern "C" double fn_abs_f(double x) {
    return fabs(x);
}



// --- Boolean operations ---


// --- Comparison operations ---
// These are already handled by native C operators in transpile_binary_expr
// when both operands have known types, so no wrappers needed.






// ============================================================================
// BITWISE OPERATIONS
// ============================================================================

static Item bitwise_type_error(const char* name) {
    log_error("%s: operands must be integer", name);
    return ItemError;
}

extern "C" Item fn_band_item(Item a, Item b) {
    Item result;
    if (apply_classified_bitwise(a, b, SIZED_BITWISE_AND, &result)) return result;
    return bitwise_type_error("band");
}

extern "C" Item fn_bor_item(Item a, Item b) {
    Item result;
    if (apply_classified_bitwise(a, b, SIZED_BITWISE_OR, &result)) return result;
    return bitwise_type_error("bor");
}

extern "C" Item fn_bxor_item(Item a, Item b) {
    Item result;
    if (apply_classified_bitwise(a, b, SIZED_BITWISE_XOR, &result)) return result;
    return bitwise_type_error("bxor");
}

extern "C" Item fn_bnot_item(Item a) {
    Item result;
    if (sized_bitwise_not(a, &result)) return result;
    LambdaNumericKind kind = lambda_numeric_kind_from_item(a);
    if (kind == LAMBDA_NUM_INTEGER) {
        // Integer is unbounded, so preserve its two's-complement identity in
        // the bigint domain instead of truncating it through an int64 lane.
        return bigint_bitwise_not(a);
    }
    if (kind == LAMBDA_NUM_INT) {
        int64_t value = runtime_integral_as_int64(a, kind);
        return pack_compact_int((__int128)int64_from_bits(~(uint64_t)value));
    }
    return bitwise_type_error("bnot");
}

extern "C" Item fn_shl_item(Item a, Item b) {
    Item result;
    if (apply_classified_shift(a, b, true, &result)) return result;
    return bitwise_type_error("shl");
}

extern "C" Item fn_shr_item(Item a, Item b) {
    Item result;
    if (apply_classified_shift(a, b, false, &result)) return result;
    return bitwise_type_error("shr");
}

extern "C" Item fn_ushr_item(Item a, Item b) {
    BitwiseIntegerValue left, right;
    if (!read_bitwise_integer(a, &left) || !read_bitwise_integer(b, &right)) {
        return bitwise_type_error("ushr");
    }
    int64_t count = right.value.sval;
    if (count < 0) {
        log_error("integer unsigned right shift negative count");
        return ItemError;
    }

    // ushr is defined in the left operand's unsigned width. An int64 must not
    // pass through a signed native shift, which would sign-extend its high bit.
    int bits = left.is_sized ? left.value.bits : 32;
    uint64_t raw = left.is_sized
        ? sized_operand_raw(&left.value) & sized_mask(bits)
        : (uint32_t)left.value.raw;
    raw = count >= bits ? 0 : raw >> count;
    return pack_sized_integer(true, bits, raw);
}
