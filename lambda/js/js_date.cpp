#include "js_realm.hpp"
#include "js_runtime_internal.hpp"
#include "lambda/core/js_well_known_names.h"
#include "../runtime/lambda-root-frame.hpp"
#include "js_state_guards.h"
#include <time.h>

// Calendar abbreviations used by Date's toString/toUTCString/toDateString and
// by the RFC-1123 parser; one definition instead of four copies.
static const char* const js_date_wday_names[] = {
    "Sun","Mon","Tue","Wed","Thu","Fri","Sat"
};
static const char* const js_date_month_names[] = {
    "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"
};

#ifdef _WIN32
// strptime/timegm are not available on Windows — provide minimal implementations
static char* strptime(const char* buf, const char* fmt, struct tm* tm) {
    if (strcmp(fmt, "%Y-%m-%dT%H:%M:%S") == 0) {
        int year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;
        if (sscanf(buf, "%d-%d-%dT%d:%d:%d", &year, &mon, &day, &hour, &min, &sec) == 6) {
            tm->tm_year = year - 1900; tm->tm_mon = mon - 1; tm->tm_mday = day;
            tm->tm_hour = hour; tm->tm_min = min; tm->tm_sec = sec; tm->tm_isdst = 0;
            return (mon >= 1 && mon <= 12 && day >= 1 && day <= 31) ? (char*)(buf + strlen(buf)) : NULL;
        }
        return NULL;
    }
    if (strcmp(fmt, "%Y-%m-%d") == 0) {
        int year = 0, mon = 0, day = 0;
        if (sscanf(buf, "%d-%d-%d", &year, &mon, &day) == 3) {
            tm->tm_year = year - 1900; tm->tm_mon = mon - 1; tm->tm_mday = day;
            tm->tm_hour = 0; tm->tm_min = 0; tm->tm_sec = 0; tm->tm_isdst = 0;
            return (mon >= 1 && mon <= 12 && day >= 1 && day <= 31) ? (char*)(buf + strlen(buf)) : NULL;
        }
        return NULL;
    }
    int day = 0, year = 0, hour = 0, min = 0, sec = 0;
    char mon[4] = {0}; char wday[4] = {0};
    if (sscanf(buf, "%3s, %d %3s %d %d:%d:%d", wday, &day, mon, &year, &hour, &min, &sec) == 7) {
        tm->tm_mday = day; tm->tm_hour = hour; tm->tm_min = min; tm->tm_sec = sec;
        tm->tm_year = year - 1900; tm->tm_mon = -1; tm->tm_isdst = 0;
        for (int i = 0; i < 12; i++) {
            if (_strnicmp(mon, js_date_month_names[i], 3) == 0) { tm->tm_mon = i; break; }
        }
        return (tm->tm_mon >= 0) ? (char*)(buf + strlen(buf)) : NULL;
    }
    return NULL;
}
static time_t timegm(struct tm* tm) { return _mkgmtime(tm); }
static inline long get_tm_gmtoff(const struct tm* t) {
    long bias = 0;
    _get_timezone(&bias);  // seconds west of UTC
    return -bias;          // tm_gmtoff is seconds east of UTC
}
#else
static inline long get_tm_gmtoff(const struct tm* t) { return t->tm_gmtoff; }
#endif

extern "C" double js_date_time_clip(double value) {
    if (isnan(value) || isinf(value) || fabs(value) > 8.64e15) return NAN;
    double clipped = value < 0 ? -floor(-value) : floor(value);
    return clipped + 0.0;
}

extern "C" double js_date_number_to_double(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_FLOAT) return it2d(value);
    if (type == LMD_TYPE_INT) return (double)it2i(value);
    if (type == LMD_TYPE_INT64) return (double)it2l(value);
    return NAN;
}

static Item js_date_to_number_status(Item value, double* out, Item (*number)(Item) = js_to_number) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_UNDEFINED || value.item == ITEM_JS_UNDEFINED) {
        *out = NAN;
        return ItemNull;
    }
    JS_ASSIGN_OR_RETURN(num, number(value));
    *out = js_date_number_to_double(num);
    return ItemNull;
}

static double js_date_to_integer(double value) {
    if (isnan(value) || isinf(value) || value == 0.0) return value;
    return value < 0.0 ? ceil(value) : floor(value);
}

static double js_date_make_day_double(double year, double month, double day) {
    if (isnan(year) || isnan(month) || isnan(day) ||
        isinf(year) || isinf(month) || isinf(day)) return NAN;
    double year_delta = floor(month / 12.0);
    double normalized_year = year + year_delta;
    double normalized_month = month - year_delta * 12.0;
    if (normalized_month < 0.0) {
        normalized_month += 12.0;
        normalized_year -= 1.0;
    }
    if (normalized_year < (double)INT64_MIN || normalized_year > (double)INT64_MAX) return NAN;
    int64_t y = (int64_t)normalized_year;
    unsigned m = (unsigned)normalized_month + 1;
    return (double)datetime_days_from_civil(y, m, 1) + day - 1.0;
}

static double js_date_make_time_double(double hour, double min, double sec, double millis) {
    if (isnan(hour) || isnan(min) || isnan(sec) || isnan(millis) ||
        isinf(hour) || isinf(min) || isinf(sec) || isinf(millis)) return NAN;
    return ((hour * 3600000.0 + min * 60000.0) + sec * 1000.0) + millis;
}

static double js_date_make_date_double(double day, double time) {
    if (isnan(day) || isnan(time) || isinf(day) || isinf(time)) return NAN;
    volatile double day_ms = day * 86400000.0;
    return day_ms + time;
}

JS_FORWARD_STATIC_EXPRESSION(time_t, js_date_seconds_from_ms, (double ms),
    (time_t)floor(ms / 1000.0))

static int js_date_millis_from_ms(double ms, time_t secs) {
    int millis = (int)(ms - (double)secs * 1000.0);
    if (millis < 0) millis += 1000;
    return millis;
}

static void js_date_localtime_minute(double ms, struct tm* out_tm) {
    time_t secs = js_date_seconds_from_ms(ms);
    struct tm offset_tm;
    localtime_r(&secs, &offset_tm);
    int offset_min = -(int)(get_tm_gmtoff(&offset_tm) / 60);
    double local_civil_ms = ms - (double)offset_min * 60000.0;
    time_t local_secs = js_date_seconds_from_ms(local_civil_ms);
    gmtime_r(&local_secs, out_tm);
}

static int64_t js_date_floor_div(int64_t value, int64_t divisor) {
    int64_t quotient = value / divisor;
    int64_t remainder = value % divisor;
    if (remainder != 0 && ((remainder < 0) != (divisor < 0))) quotient--;
    return quotient;
}

static double js_date_local_fallback_offset_ms(void) {
    struct tm ref = {};
    ref.tm_year = 70;
    ref.tm_mon = 0;
    ref.tm_mday = 1;
    ref.tm_isdst = -1;
    time_t ref_time = mktime(&ref);
    return -(double)ref_time * 1000.0;
}

static double js_date_make_civil_ms_from_parts(int year, int month, int day,
        int hour, int minute, int second, int millis) {
    int64_t month_index = month;
    int64_t year_adjust = js_date_floor_div(month_index, 12);
    int normalized_month = (int)(month_index - year_adjust * 12);
    int64_t normalized_year = (int64_t)year + year_adjust;
    int64_t days = datetime_days_from_civil(normalized_year, (unsigned)(normalized_month + 1), 1)
        + (int64_t)day - 1;
    return (((((double)days * 24.0 + (double)hour) * 60.0 + (double)minute) * 60.0)
        + (double)second) * 1000.0 + (double)millis;
}

static double js_date_make_utc_ms_from_parts(int year, int month, int day,
        int hour, int minute, int second, int millis, bool local_time) {
    double civil_ms = js_date_make_civil_ms_from_parts(year, month, day, hour, minute, second, millis);
    if (!local_time) return civil_ms;

    double result = civil_ms - js_date_local_fallback_offset_ms();
    for (int i = 0; i < 4; i++) {
        time_t secs = (time_t)floor(result / 1000.0);
        int result_millis = (int)(result - (double)secs * 1000.0);
        if (result_millis < 0) result_millis += 1000;
        struct tm observed;
        if (!localtime_r(&secs, &observed)) break;
        double observed_ms = js_date_make_civil_ms_from_parts(observed.tm_year + 1900,
            observed.tm_mon, observed.tm_mday, observed.tm_hour, observed.tm_min,
            observed.tm_sec, result_millis);
        double delta = observed_ms - civil_ms;
        if (fabs(delta) < 1.0) return result;
        result -= delta;
    }
    return result;
}

static double js_date_mktime_ms_or_fallback(struct tm* tm, int millis,
        int year, int month, int day, int hour, int minute, int second) {
    time_t secs = mktime(tm);
    if (secs != (time_t)-1) {
        struct tm local_tm;
        localtime_r(&secs, &local_tm);
        int offset_min = -(int)(get_tm_gmtoff(&local_tm) / 60);
        double day_value = js_date_make_day_double((double)year, (double)month, (double)day);
        double time_value = js_date_make_time_double((double)hour, (double)minute, (double)second, (double)millis);
        return js_date_make_date_double(day_value, time_value) + (double)offset_min * 60000.0;
    }
    return js_date_make_utc_ms_from_parts(year, month, day, hour, minute, second, millis, true);
}

static bool js_date_parse_fixed_digits(const char** cursor, const char* end, int count, int* out_value) {
    const char* p = *cursor;
    if (end - p < count) return false;
    int value = 0;
    for (int i = 0; i < count; i++) {
        if (!isdigit((unsigned char)p[i])) return false;
        value = value * 10 + (p[i] - '0');
    }
    *cursor = p + count;
    *out_value = value;
    return true;
}

static bool js_date_parse_iso_ms(String* s, double* out_ms) {
    if (!s || !out_ms) return false;
    const char* p = s->chars;
    const char* end = s->chars + s->len;

    int sign = 1;
    int year_digits = 4;
    if (p < end && (*p == '+' || *p == '-')) {
        sign = (*p == '-') ? -1 : 1;
        p++;
        year_digits = 6;
    }
    int year_abs = 0;
    if (!js_date_parse_fixed_digits(&p, end, year_digits, &year_abs)) return false;
    if (sign < 0 && year_abs == 0) return false;
    int year = sign * year_abs;

    int month = 1;
    int day = 1;
    if (p < end) {
        if (*p++ != '-') return false;
        if (!js_date_parse_fixed_digits(&p, end, 2, &month)) return false;
        if (p < end && *p == '-') {
            p++;
            if (!js_date_parse_fixed_digits(&p, end, 2, &day)) return false;
        } else if (p < end && *p != 'T') {
            return false;
        }
    }

    // Date subclasses inherit Date methods; reading the hidden slot through
    // property lookup can re-enter prototype dispatch instead of validating this receiver.
    bool has_time = false;
    bool has_offset = false;
    int hour = 0, minute = 0, second = 0, millis = 0;
    int offset_sign = 1, offset_hour = 0, offset_minute = 0;
    if (p < end && *p == 'T') {
        has_time = true;
        p++;
        if (!js_date_parse_fixed_digits(&p, end, 2, &hour)) return false;
        if (p >= end || *p++ != ':') return false;
        if (!js_date_parse_fixed_digits(&p, end, 2, &minute)) return false;
        if (p < end && *p == ':') {
            p++;
            if (!js_date_parse_fixed_digits(&p, end, 2, &second)) return false;
            if (p < end && *p == '.') {
                p++;
                int digits = 0;
                while (p < end && isdigit((unsigned char)*p)) {
                    if (digits < 3) millis = millis * 10 + (*p - '0');
                    digits++;
                    p++;
                }
                if (digits == 0) return false;
                while (digits < 3) { millis *= 10; digits++; }
            }
        }
        if (p < end && *p == 'Z') {
            has_offset = true;
            p++;
        } else if (p < end && (*p == '+' || *p == '-')) {
            has_offset = true;
            offset_sign = (*p == '-') ? -1 : 1;
            p++;
            if (!js_date_parse_fixed_digits(&p, end, 2, &offset_hour)) return false;
            if (p < end && *p == ':') p++;
            if (!js_date_parse_fixed_digits(&p, end, 2, &offset_minute)) return false;
        }
    }
    if (p != end) return false;

    double ms;
    if (has_time && !has_offset) {
        ms = js_date_make_utc_ms_from_parts(year, month - 1, day, hour, minute, second, millis, true);
    } else {
        double day_value = js_date_make_day_double((double)year, (double)(month - 1), (double)day);
        double time_value = js_date_make_time_double((double)hour, (double)minute, (double)second, (double)millis);
        ms = js_date_make_date_double(day_value, time_value);
        if (has_offset) {
            double offset_ms = (double)offset_sign * ((double)offset_hour * 60.0 + (double)offset_minute) * 60000.0;
            ms -= offset_ms;
        }
    }
    *out_ms = js_date_time_clip(ms);
    return true;
}

static char* js_date_parse_full_month(const char* text, struct tm* tm) {
    if (!text || !tm) return nullptr;
    // Date strings used by web libraries commonly spell the month in full and
    // include a comma; keep this form on the same civil-date path as Date.parse.
    *tm = {};
    return strptime(text, "%B %d, %Y %H:%M:%S", tm);
}

static void js_date_format_year(char* buf, size_t size, int year) {
    if (year < 0) snprintf(buf, size, "-%04d", -year);
    else snprintf(buf, size, "%04d", year);
}

static void js_date_format_iso_year(char* buf, size_t size, int year) {
    if (year >= 0 && year <= 9999) snprintf(buf, size, "%04d", year);
    else if (year < 0) snprintf(buf, size, "-%06d", -year);
    else snprintf(buf, size, "+%06d", year);
}

extern "C" Item js_date_now(void) {
    double ms = js_performance_epoch_ms();
    ms = js_date_time_clip(ms);
    return (Item){.item = i2it((int64_t)ms)};
}

// new Date() — returns a map that acts as a Date object.
// Stores the current timestamp so .getTime() can retrieve it at runtime.
// The transpiler handles new Date().getTime() as a special case (→ js_date_now()),
// but js_date_new() is needed if the Date object is stored in a variable first.

static void js_date_set_instance_prototype(Item obj) {
    JS_ROOTS(roots, object_root, obj, constructor_root, ItemNull, prototype_root, ItemNull);
    Item date_key = js_name_item("Date", 4);
    constructor_root.set(js_get_global_property(date_key));
    if (get_type_id(constructor_root.get()) == LMD_TYPE_FUNC) {
        prototype_root.set(js_get_name_key(constructor_root.get(), "prototype", 9));
        // Name creation and prototype lookup may compact the new Date object
        // before class identity is attached to its instance prototype.
        if (get_type_id(prototype_root.get()) == LMD_TYPE_MAP) {
            js_set_prototype(object_root.get(), prototype_root.get());
        }
    }
}

extern "C" Item js_date_get_time_value(Item date_obj, bool* found) {
    if (found) *found = false;
    if (get_type_id(date_obj) != LMD_TYPE_MAP) return ItemNull;
    NameRef key = mvp_lmd_internal_name(LMD_INTERNAL_DATE);
    ShapeEntry* field = key ? typemap_hash_lookup_key((TypeMap*)date_obj.map->type, key) : NULL;
    if (found) *found = field != NULL;
    return field ? map_shape_field_to_item(date_obj.map->data, field) : ItemNull;
}

extern "C" Item js_date_store_time_value(Item receiver, double milliseconds) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object(roots, receiver);
    NameRef key = mvp_lmd_internal_name(LMD_INTERNAL_DATE);
    // Date's internal slot is shared by both engines and stays writable when
    // the public object is frozen. Public names cannot forge this private key.
    Item value = push_d(milliseconds);
    if (!key || get_type_id(object.get()) != LMD_TYPE_MAP) return ItemError;
    TypeMap* shape = (TypeMap*)object.get().map->type;
    if (shape->js_meta) {
        // metadata-bearing native maps use the existing JS storage admission.
        JS_ASSIGN_OR_RETURN(stored, js_define_own_key_storage(object.get(), Item{.item = s2it(key)}, value));
    } else if (!map_shape_set(object.get().map, key, value)) return ItemError;
    return push_d(milliseconds);
}

static const JsDateOps js_date_default_ops = {
    js_to_number, js_date_get_time_value, js_date_store_time_value,
    [](bool range, const char* message) {
        return range ? js_throw_range_error(message) : js_throw_type_error(message);
    }
};

extern "C" Item js_date_new(void) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object_root(roots, js_new_object_with_class(JS_CLASS_DATE));
    Item time_val = js_date_now();
    JS_ASSIGN_OR_RETURN(stored, js_date_store_time_value(object_root.get(), js_date_number_to_double(time_val)));
    js_date_set_instance_prototype(object_root.get());
    return object_root.get();
}

// Date() without 'new' — returns a string representation of the current date/time
extern "C" Item js_date_now_string(void) {
    Item date = js_date_new();
    return js_date_method(date, 17);
}

// new Date(value) — accepts a numeric timestamp (ms since epoch) or a date string
extern "C" Item js_date_new_from(Item value) {
    JS_ROOTS(roots,
        value_root, value,
        object_root, js_new_object_with_class(JS_CLASS_DATE));
    TypeId tid = get_type_id(value_root.get());

    // helper: store ms with TimeClip validation (|v| > 8.64e15 → NaN)
    Item stored = ItemNull;
    auto store_time = [&](double ms) {
        stored = js_date_store_time_value(object_root.get(), js_date_time_clip(ms));
    };

    if (tid == LMD_TYPE_INT || tid == LMD_TYPE_INT64 || tid == LMD_TYPE_FLOAT) {
        double ms;
        if (tid == LMD_TYPE_FLOAT) ms = it2d(value_root.get());
        else ms = (double)it2i(value_root.get());
        store_time(ms);
    } else if (tid == LMD_TYPE_STRING) {
        // parse date string — try ISO 8601 format
        String* s = it2s(value_root.get());
        // ES spec: extended year "-000000" is invalid (year zero must be "+000000")
        if (s && s->len >= 7 && memcmp(s->chars, "-000000", 7) == 0) {
            store_time(NAN);
        } else if (s) {
            double iso_ms;
            if (js_date_parse_iso_ms(s, &iso_ms)) {
                store_time(iso_ms);
                goto date_done;
            }
            struct tm tm = {};
            char* rest = strptime(s->chars, "%Y-%m-%dT%H:%M:%S", &tm);
            if (!rest) rest = js_date_parse_full_month(s->chars, &tm);
            if (!rest) rest = strptime(s->chars, "%a %b %d %Y %H:%M:%S", &tm);
            if (!rest) rest = strptime(s->chars, "%c", &tm);
            if (rest) {
                time_t t = timegm(&tm);
                double ms = (double)t * 1000.0;
                // Parse fractional seconds (e.g. ".872" → 872ms)
                if (rest && *rest == '.') {
                    char* end_frac;
                    double frac = strtod(rest, &end_frac);
                    ms += frac * 1000.0;
                    rest = end_frac;
                }
                store_time(ms);
            } else {
                // fallback: try mktime (local time)
                struct tm tm2 = {};
                if (sscanf(s->chars, "%d-%d-%d", &tm2.tm_year, &tm2.tm_mon, &tm2.tm_mday) == 3) {
                    tm2.tm_year -= 1900;
                    tm2.tm_mon -= 1;
                    time_t t = mktime(&tm2);
                    double ms = (double)t * 1000.0;
                    store_time(ms);
                } else {
                    // If unparseable, set NaN (Invalid Date)
                    store_time(NAN);
                }
            }
        } else {
            store_time(NAN);
        }
    } else if (tid == LMD_TYPE_MAP) {
        // Date object: extract _time from the other Date
        bool has_time = false;
        Item other_time = js_date_get_time_value(value_root.get(), &has_time);
        if (has_time && (get_type_id(other_time) == LMD_TYPE_FLOAT || get_type_id(other_time) == LMD_TYPE_INT || get_type_id(other_time) == LMD_TYPE_INT64)) {
            double ms = js_date_number_to_double(other_time);
            store_time(ms);
        } else {
            // Non-Date object: ToPrimitive(value, default) per ES spec §21.4.2.
            // J39-1b: route through unified js_to_primitive (ES §7.1.1).
            JS_ASSIGN_OR_RETURN(prim, js_to_primitive(value_root.get(), JS_HINT_DEFAULT));
            // Symbol results → throw TypeError
            if (js_is_symbol(prim)) {
                return js_throw_type_error("Cannot convert a Symbol value to a number");
            }
            TypeId pt = get_type_id(prim);
            // Dispatch on ToPrimitive result type
            if (pt == LMD_TYPE_STRING) {
                // Re-enter Date constructor with the string
                return js_date_new_from(prim);
            } else {
                // ToNumber on the primitive
                JS_ASSIGN_OR_RETURN(num, js_to_number(prim));
                TypeId nt = get_type_id(num);
                if (nt == LMD_TYPE_FLOAT)
                    store_time(it2d(num));
                else if (nt == LMD_TYPE_INT)
                    store_time((double)it2i(num));
                else if (nt == LMD_TYPE_INT64)
                    store_time((double)it2l(num));
                else
                    store_time(NAN);
            }
        }
    } else {
        // Per spec: ToNumber(value) then TimeClip
        // null→0, undefined→NaN, true→1, false→0
        Item num = js_to_number(value_root.get());
        TypeId nt = get_type_id(num);
        if (nt == LMD_TYPE_FLOAT) store_time(it2d(num));
        else if (nt == LMD_TYPE_INT) store_time((double)it2i(num));
        else if (nt == LMD_TYPE_INT64) store_time((double)it2l(num));
        else store_time(NAN);
    }
date_done:
    if (item_is_error(stored)) return stored;
    js_date_set_instance_prototype(object_root.get());
    return object_root.get();
}

// Date.UTC(year, month[, day[, hour[, min[, sec[, ms]]]]]) — returns ms since epoch
extern "C" Item js_date_utc(Item args_array) {
    int len = (int)js_array_length(args_array);
    double parts[7] = {NAN, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0};
    int count = len < 7 ? len : 7;
    for (int i = 0; i < count; i++) {
        JS_ASSIGN_OR_RETURN(num, js_to_number(js_elements_get_int(args_array, i)));
        parts[i] = js_date_number_to_double(num);
    }

    return push_d(js_date_components_time(parts, false, true));
}

static double js_date_make_local_setter_ms(struct tm* tm, int old_millis);

extern "C" double js_date_components_time(double* parts, bool local, bool relative_year) {
    for (int i = 0; i < 7; i++) {
        if (!isfinite(parts[i])) return NAN;
        parts[i] = js_date_to_integer(parts[i]);
    }
    double year = parts[0];
    if (relative_year && year >= 0.0 && year <= 99.0) year += 1900.0;
    double day = js_date_make_day_double(year, parts[1], parts[2]);
    double time = js_date_make_time_double(parts[3], parts[4], parts[5], parts[6]);
    double ms = js_date_make_date_double(day, time);
    if (local && isfinite(ms)) {
        // normalize in double before narrowing to tm; huge input components must not overflow int.
        if (fabs(ms) > 8.64e15 + 86400000.0) return NAN;
        time_t seconds = js_date_seconds_from_ms(ms);
        struct tm civil;
        gmtime_r(&seconds, &civil);
        ms = js_date_make_local_setter_ms(&civil, js_date_millis_from_ms(ms, seconds));
    }
    return js_date_time_clip(ms);
}

// v11: Date instance method dispatch
// method_id: 0=getTime, 1=getFullYear, 2=getMonth, 3=getDate,
//   4=getHours, 5=getMinutes, 6=getSeconds, 7=getMilliseconds,
//   8=toISOString, 9=toLocaleDateString
extern "C" Item js_date_method(Item date_obj, int method_id) {
    return js_date_method_with_ops(date_obj, method_id, &js_date_default_ops);
}

extern "C" Item js_date_method_with_ops(Item date_obj, int method_id, const JsDateOps* ops) {
    // extract epoch-ms from the _time property
    bool has_time = false;
    Item time_val = ops->read(date_obj, &has_time);

    // guard: if no _time property, receiver is not a Date object — TypeError per ES spec
    TypeId tv_type = get_type_id(time_val);
    if (!has_time || (tv_type != LMD_TYPE_FLOAT && tv_type != LMD_TYPE_INT && tv_type != LMD_TYPE_INT64)) {
        // The transpiler routes .toISOString() here unconditionally;
        // non-Date objects may have their own methods via prototype chain.
        if (ops == &js_date_default_ops && method_id == 8) { // toISOString
            Item mk = js_name_item("toISOString", 11);
            Item fn = js_get_reference(date_obj, mk);
            if (js_is_callable(fn)) {
                return js_call_function(fn, date_obj, nullptr, 0);
            }
        }
        return ops->error(false, "this is not a Date object");
    }

    double ms = js_date_number_to_double(time_val);
    if (method_id == 0) { // getTime
        return push_d(ms);
    }
    // NaN (Invalid Date) handling
    if (isnan(ms)) {
        if (method_id == 8) // toISOString: throw RangeError for Invalid Date
            return ops->error(true, "Invalid time value");
        if (method_id == 17 || method_id == 9) // toString, toLocaleDateString
            return js_name_item("Invalid Date", 12);
        return push_d(NAN);
    }
    time_t secs = js_date_seconds_from_ms(ms);
    struct tm tm;
    js_date_localtime_minute(ms, &tm);
    switch (method_id) {
        case 1: return (Item){.item = i2it(tm.tm_year + 1900)}; // getFullYear
        case 2: return (Item){.item = i2it(tm.tm_mon)};         // getMonth (0-based)
        case 3: return (Item){.item = i2it(tm.tm_mday)};        // getDate
        case 4: return (Item){.item = i2it(tm.tm_hour)};        // getHours
        case 5: return (Item){.item = i2it(tm.tm_min)};         // getMinutes
        case 6: return (Item){.item = i2it(tm.tm_sec)};         // getSeconds
        case 7: {                                                // getMilliseconds
            int millis = js_date_millis_from_ms(ms, secs);
            return (Item){.item = i2it(millis)};
        }
        case 8: { // toISOString
            char buf[40];
            char year_buf[16];
            struct tm utc;
            gmtime_r(&secs, &utc);
            int millis = js_date_millis_from_ms(ms, secs);
            js_date_format_iso_year(year_buf, sizeof(year_buf), utc.tm_year + 1900);
            snprintf(buf, sizeof(buf), "%s-%02d-%02dT%02d:%02d:%02d.%03dZ",
                year_buf, utc.tm_mon + 1, utc.tm_mday,
                utc.tm_hour, utc.tm_min, utc.tm_sec, millis);
            return js_name_item(buf);
        }
        case 9: { // toLocaleDateString
            char buf[32];
            snprintf(buf, sizeof(buf), "%d/%d/%04d",
                tm.tm_mon + 1, tm.tm_mday, tm.tm_year + 1900);
            return js_name_item(buf);
        }
        default: break;
    }
    // UTC variants: use gmtime_r
    if (method_id >= 10 && method_id <= 16) {
        struct tm utc;
        gmtime_r(&secs, &utc);
        switch (method_id) {
            case 10: return (Item){.item = i2it(utc.tm_year + 1900)}; // getUTCFullYear
            case 11: return (Item){.item = i2it(utc.tm_mon)};         // getUTCMonth (0-based)
            case 12: return (Item){.item = i2it(utc.tm_mday)};        // getUTCDate
            case 13: return (Item){.item = i2it(utc.tm_hour)};        // getUTCHours
            case 14: return (Item){.item = i2it(utc.tm_min)};         // getUTCMinutes
            case 15: return (Item){.item = i2it(utc.tm_sec)};         // getUTCSeconds
            case 16: {                                                 // getUTCMilliseconds
                int millis = js_date_millis_from_ms(ms, secs);
                return (Item){.item = i2it(millis)};
            }
            default: break;
        }
    }
    // toString: produce a human-readable date string parseable by new Date(str)
    if (method_id == 17) {
        struct tm utc;
        gmtime_r(&secs, &utc);
        // JS-style: "Thu Jun 09 3141 02:06:53 GMT+0000"
        char buf[64];
        char year_buf[16];
        js_date_format_year(year_buf, sizeof(year_buf), utc.tm_year + 1900);
        snprintf(buf, sizeof(buf), "%s %s %02d %s %02d:%02d:%02d GMT+0000",
            js_date_wday_names[utc.tm_wday], js_date_month_names[utc.tm_mon], utc.tm_mday,
            year_buf, utc.tm_hour, utc.tm_min, utc.tm_sec);
        return js_name_item(buf);
    }
    return ItemNull;
}

static Item js_date_to_json(Item this_val) {
    TypeId this_type = get_type_id(this_val);
    if (this_type == LMD_TYPE_NULL || this_type == LMD_TYPE_UNDEFINED ||
        this_val.item == ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Date.prototype.toJSON called on null or undefined");
    }
    Item obj = js_to_object(this_val);
    JS_ASSIGN_OR_RETURN(tv, js_to_primitive(obj, JS_HINT_NUMBER));
    TypeId tv_type = get_type_id(tv);
    if (tv_type == LMD_TYPE_INT || tv_type == LMD_TYPE_INT64 || tv_type == LMD_TYPE_FLOAT) {
        double tv_num = js_date_number_to_double(tv);
        if (isnan(tv_num) || isinf(tv_num)) return ItemNull;
    }
    Item iso_key = js_name_item("toISOString", 11);
    JS_ASSIGN_OR_RETURN(iso_fn, js_get_reference(obj, iso_key));
    if (!js_is_callable(iso_fn)) {
        return js_throw_type_error("Date.prototype.toJSON toISOString is not callable");
    }
    return js_call_function(iso_fn, obj, NULL, 0);
}

// v20: Date setter methods — mutate internal _time timestamp
// method_id: 20=setTime, 21=setFullYear, 22=setMonth, 23=setDate,
//   24=setHours, 25=setMinutes, 26=setSeconds, 27=setMilliseconds,
//   30=setUTCFullYear, 31=setUTCMonth, 32=setUTCDate,
//   33=setUTCHours, 34=setUTCMinutes, 35=setUTCSeconds, 36=setUTCMilliseconds
// 40=getDay, 41=getUTCDay, 42=getTimezoneOffset, 43=valueOf, 44=toJSON,
// 45=toUTCString, 46=toDateString, 47=toTimeString
static void js_date_apply_setter_components(double* parts, int method_id,
        double v0, double v1, double v2, double v3,
        Item arg1, Item arg2, Item arg3) {
    // setter groups replace contiguous calendar fields; retain doubles until normalization.
    int first = method_id >= 30 ? method_id - 30 : method_id - 21;
    const int widths[] = {3, 2, 1, 4, 3, 2, 1};
    const double values[] = {v0, v1, v2, v3};
    const Item arguments[] = {ItemNull, arg1, arg2, arg3};
    for (int i = 0; i < widths[first]; i++)
        if (arguments[i].item != ItemError.item) parts[first + i] = values[i];
}

static double js_date_make_local_setter_ms(struct tm* tm, int old_millis) {
    tm->tm_isdst = -1;
    int new_year = tm->tm_year + 1900;
    int new_month = tm->tm_mon;
    int new_day = tm->tm_mday;
    int new_hour = tm->tm_hour;
    int new_minute = tm->tm_min;
    int new_second = tm->tm_sec;
    double local_ms = js_date_mktime_ms_or_fallback(tm, old_millis,
        new_year, new_month, new_day, new_hour, new_minute, new_second);
    time_t local_secs = js_date_seconds_from_ms(local_ms);
    struct tm local_tm;
    localtime_r(&local_secs, &local_tm);
    int offset_min = -(int)(get_tm_gmtoff(&local_tm) / 60);
    double day_value = js_date_make_day_double((double)new_year, (double)new_month, (double)new_day);
    double time_value = js_date_make_time_double((double)new_hour, (double)new_minute,
        (double)new_second, (double)old_millis);
    return js_date_make_date_double(day_value, time_value) + (double)offset_min * 60000.0;
}

extern "C" Item js_date_setter(Item date_obj, int method_id, Item arg0, Item arg1, Item arg2, Item arg3) {
    return js_date_setter_with_ops(date_obj, method_id, arg0, arg1, arg2, arg3, &js_date_default_ops);
}

extern "C" Item js_date_setter_with_ops(Item date_obj, int method_id,
        Item arg0, Item arg1, Item arg2, Item arg3, const JsDateOps* ops) {
    RootFrame roots(5);
    if (!roots.valid()) return ItemError;
    uint64_t homes[4] = {};
    Rooted<Item> owner(roots, date_obj),
        a0(roots, lambda_item_adopt_scalar_home(arg0, &homes[0])),
        a1(roots, lambda_item_adopt_scalar_home(arg1, &homes[1])),
        a2(roots, lambda_item_adopt_scalar_home(arg2, &homes[2])),
        a3(roots, lambda_item_adopt_scalar_home(arg3, &homes[3]));
    if (ops == &js_date_default_ops && method_id == 43 && get_type_id(date_obj) == LMD_TYPE_STRING) {
        return date_obj;
    }
    if (ops == &js_date_default_ops && method_id == 43 && get_type_id(date_obj) == LMD_TYPE_MAP) {
        bool own_value_of = false;
        Item fn = js_map_shape_lookup_ext(date_obj.map, "valueOf", 7, &own_value_of);
        if (own_value_of && js_is_callable(fn)) {
            return js_call_function(fn, date_obj, nullptr, 0);
        }
    }

    bool has_time = false;
    // Date's internal slot is intentionally hidden from ordinary property lookup;
    // setters must read the same own storage used by Date getters and constructors.
    Item time_val = ops->read(owner.get(), &has_time);

    // guard: if no _time property, receiver is not a Date object — TypeError per ES spec
    TypeId tv_type = get_type_id(time_val);
    if (!has_time || (tv_type != LMD_TYPE_FLOAT && tv_type != LMD_TYPE_INT && tv_type != LMD_TYPE_INT64)) {
        if (ops == &js_date_default_ops && method_id == 43) { // valueOf — non-Date: check own/prototype valueOf first
            // The transpiler unconditionally routes *.valueOf() here, so we must
            // handle non-Date objects by looking up their own valueOf function.
            Item vo_key = js_name_item("valueOf", 7);
            Item fn = js_get_reference(date_obj, vo_key);
            if (js_is_callable(fn)) {
                return js_call_function(fn, date_obj, nullptr, 0);
            }
            return date_obj;
        }
        if (ops == &js_date_default_ops && method_id == 44) { // toJSON — non-Date: check own/prototype toJSON first
            return js_date_to_json(date_obj);
        }
        return ops->error(false, "this is not a Date object");
    }

    double ms = js_date_number_to_double(time_val);

    auto is_present = [](Item v) -> bool {
        return v.item != ItemError.item;
    };

    auto store_ms = [&](double new_ms) -> Item {
        new_ms = js_date_time_clip(new_ms);
        return ops->store(owner.get(), new_ms);
    };

    // getDay / getUTCDay / getTimezoneOffset / valueOf / toJSON / toUTCString / toDateString / toTimeString
    if (method_id >= 40) {
        if (method_id == 51) { // setYear — Annex B
            // ES spec: ToNumber(symbol) throws TypeError
            if (js_is_symbol(arg0)) {
                return ops->error(false, "Cannot convert a Symbol value to a number");
            }
            double y = NAN;
            JS_ASSIGN_OR_RETURN(y_status, js_date_to_number_status(a0.get(), &y, ops->number));
            if (!isfinite(y)) return store_ms(NAN);
            y = js_date_to_integer(y);
            if (y >= 0 && y <= 99) y += 1900;
            bool base_was_nan = isnan(ms);
            double base_ms = base_was_nan ? 0.0 : ms;
            time_t base_secs = js_date_seconds_from_ms(base_ms);
            struct tm tm;
            if (base_was_nan) gmtime_r(&base_secs, &tm);
            else js_date_localtime_minute(base_ms, &tm);
            double parts[] = {y, (double)tm.tm_mon, (double)tm.tm_mday,
                (double)tm.tm_hour, (double)tm.tm_min, (double)tm.tm_sec,
                (double)js_date_millis_from_ms(base_ms, base_secs)};
            return store_ms(js_date_components_time(parts, true, false));
        }
        // NaN (Invalid Date) handling
        if (isnan(ms)) {
            if (method_id == 43) { // valueOf — return NaN
                return push_d(NAN);
            }
            if (method_id == 44) // toJSON — return null for Invalid Date
                return ItemNull;
            if (method_id == 45 || method_id == 46 || method_id == 47) // string representations
                return js_name_item("Invalid Date", 12);
            return push_d(NAN);
        }
        time_t secs = js_date_seconds_from_ms(ms);
        if (method_id == 40) { // getDay
            struct tm tm; js_date_localtime_minute(ms, &tm);
            return (Item){.item = i2it(tm.tm_wday)};
        }
        if (method_id == 41) { // getUTCDay
            struct tm utc; gmtime_r(&secs, &utc);
            return (Item){.item = i2it(utc.tm_wday)};
        }
        if (method_id == 42) { // getTimezoneOffset
            struct tm local_tm; localtime_r(&secs, &local_tm);
            // tm_gmtoff is seconds east of UTC; getTimezoneOffset returns minutes west of UTC
            int offset_min = -(int)(get_tm_gmtoff(&local_tm) / 60);
            return (Item){.item = i2it(offset_min)};
        }
        if (method_id == 43) { // valueOf — same as getTime
            return push_d(ms);
        }
        if (method_id == 44) { // toJSON — same as toISOString
            return js_date_to_json(date_obj);
        }
        if (method_id == 45) { // toUTCString
            struct tm utc; gmtime_r(&secs, &utc);
            char buf[64];
            char year_buf[16];
            js_date_format_year(year_buf, sizeof(year_buf), utc.tm_year + 1900);
            snprintf(buf, sizeof(buf), "%s, %02d %s %s %02d:%02d:%02d GMT",
                js_date_wday_names[utc.tm_wday], utc.tm_mday, js_date_month_names[utc.tm_mon],
                year_buf, utc.tm_hour, utc.tm_min, utc.tm_sec);
            return js_name_item(buf);
        }
        if (method_id == 46) { // toDateString
            struct tm tm; js_date_localtime_minute(ms, &tm);
            char buf[32];
            char year_buf[16];
            js_date_format_year(year_buf, sizeof(year_buf), tm.tm_year + 1900);
            snprintf(buf, sizeof(buf), "%s %s %02d %s",
                js_date_wday_names[tm.tm_wday], js_date_month_names[tm.tm_mon], tm.tm_mday, year_buf);
            return js_name_item(buf);
        }
        if (method_id == 47) { // toTimeString
            struct tm tm; js_date_localtime_minute(ms, &tm);
            struct tm offset_tm; localtime_r(&secs, &offset_tm);
            long gmtoff = get_tm_gmtoff(&offset_tm);
            int h_off = (int)(gmtoff / 3600);
            int m_off = (int)((gmtoff % 3600) / 60);
            if (m_off < 0) m_off = -m_off;
            char buf[64];
            snprintf(buf, sizeof(buf), "%02d:%02d:%02d GMT%+03d%02d",
                tm.tm_hour, tm.tm_min, tm.tm_sec, h_off, m_off);
            return js_name_item(buf);
        }
        if (method_id == 50) { // getYear — Annex B: returns year - 1900
            struct tm tm; js_date_localtime_minute(ms, &tm);
            return (Item){.item = i2it(tm.tm_year)}; // tm_year is already year - 1900
        }
        return ItemNull;
    }

    if (method_id == 20) { // setTime
        double new_ms = NAN;
        JS_ASSIGN_OR_RETURN(new_ms_status, js_date_to_number_status(a0.get(), &new_ms, ops->number));
        return store_ms(new_ms);
    }

    // Date setters (methods 21-36): local (21-27) and UTC (30-36)
    // ES spec: call ToNumber on all present arguments first (left-to-right, for side effects),
    // then check NaN on date/args, then compute. This ensures valueOf/toString side effects
    // and Symbol TypeError throws happen in the correct order.
    if (method_id >= 21 && method_id <= 36) {
        double v0 = NAN;
        JS_ASSIGN_OR_RETURN(v0_status, js_date_to_number_status(a0.get(), &v0, ops->number));

        double v1 = NAN;
        if (is_present(arg1)) {
            JS_ASSIGN_OR_RETURN(v1_status, js_date_to_number_status(a1.get(), &v1, ops->number));
        }
        double v2 = NAN;
        if (is_present(arg2)) {
            JS_ASSIGN_OR_RETURN(v2_status, js_date_to_number_status(a2.get(), &v2, ops->number));
        }
        double v3 = NAN;
        if (is_present(arg3)) {
            JS_ASSIGN_OR_RETURN(v3_status, js_date_to_number_status(a3.get(), &v3, ops->number));
        }

        // invalid receivers preserve callback writes except the full-year setters, which recover from +0.
        bool date_was_nan = isnan(ms);
        bool recover = method_id == 21 || method_id == 30;
        if (date_was_nan && !recover) return push_d(NAN);
        if (date_was_nan) ms = 0;
        bool local = method_id < 30;
        time_t seconds = js_date_seconds_from_ms(ms);
        struct tm tm;
        if (local && !date_was_nan) js_date_localtime_minute(ms, &tm);
        else gmtime_r(&seconds, &tm);
        double parts[] = {(double)tm.tm_year + 1900, (double)tm.tm_mon, (double)tm.tm_mday,
            (double)tm.tm_hour, (double)tm.tm_min, (double)tm.tm_sec,
            (double)js_date_millis_from_ms(ms, seconds)};
        js_date_apply_setter_components(parts, method_id, v0, v1, v2, v3, arg1, arg2, arg3);
        return store_ms(js_date_components_time(parts, local, false));
    }

    return ItemNull;
}

// v20: new Date(year, month [, day, hours, minutes, seconds, ms]) — multi-arg constructor
// ES §21.4.2.1 step 3: Call ToNumber on each present argument in left-to-right order
// (for side effects), THEN check NaN, THEN compute final time. Exceptions from any
// ToNumber must propagate immediately and halt remaining coercions.
extern "C" Item js_date_new_multi(Item args_array) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> arguments(roots, args_array), object(roots, ItemNull);
    int len = (int)js_array_length(arguments.get());
    double parts[7] = {NAN, NAN, 1, 0, 0, 0, 0};
    for (int i = 0; i < len && i < 7; i++) {
        JS_ASSIGN_OR_RETURN(status, js_date_to_number_status(js_elements_get_int(arguments.get(), i), &parts[i]));
    }
    double ms = js_date_components_time(parts, true, true);
    object.set(js_new_object_with_class(JS_CLASS_DATE));
    JS_ASSIGN_OR_RETURN(stored, js_date_default_ops.store(object.get(), ms));
    js_date_set_instance_prototype(object.get());
    return object.get();
}

// v20: Date.parse(string) — parse a date string, return ms since epoch
extern "C" Item js_date_parse(Item str_item) {
    JS_ASSIGN_OR_RETURN(str_val, js_to_string(str_item));
    return js_date_parse_text(it2s(str_val));
}

extern "C" Item js_date_parse_text(String* s) {
    if (!s || s->len == 0) {
        return push_d(NAN);
    }
    // ES spec: extended year "-000000" is invalid (year zero must be "+000000")
    if (s->len >= 7 && memcmp(s->chars, "-000000", 7) == 0) {
        return push_d(NAN);
    }
    double iso_ms;
    if (js_date_parse_iso_ms(s, &iso_ms)) {
        return push_d(iso_ms);
    }
    struct tm tm = {};
    // Try ISO 8601 first
    if (strptime(s->chars, "%Y-%m-%dT%H:%M:%S", &tm) ||
        strptime(s->chars, "%Y-%m-%d", &tm) ||
        strptime(s->chars, "%a, %d %b %Y %H:%M:%S", &tm) ||
        strptime(s->chars, "%d %b %Y %H:%M:%S", &tm) ||
        strptime(s->chars, "%a %b %d %Y %H:%M:%S", &tm) ||
        js_date_parse_full_month(s->chars, &tm) ||
        strptime(s->chars, "%c", &tm)) {
        time_t t = timegm(&tm);
        double ms = (double)t * 1000.0;
        return push_d(ms);
    }
    return push_d(NAN);
}
