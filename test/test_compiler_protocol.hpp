#pragma once

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../lambda/runtime/compiler_timing.hpp"

// named fields preserve schema-1 compatibility as optional timing columns grow.
inline int lambda_timing_field(const char* line, const char* key, uint64_t* value) {
    bool found = false;
    size_t length = strlen(key);
    for (const char* token = line; *token;) {
        while (*token == ' ' || *token == '\t' || *token == '\r' || *token == '\n') token++;
        if (!*token) break;
        const char* end = token;
        while (*end && *end != ' ' && *end != '\t' && *end != '\r' && *end != '\n') end++;
        if ((size_t)(end-token) >= length && !strncmp(token,key,length)) {
            if (found || token[length] < '0' || token[length] > '9') return -1;
            errno = 0;
            char* parsed_end = nullptr;
            unsigned long long parsed = strtoull(token+length,&parsed_end,10);
            if (errno == ERANGE || parsed_end != end) return -1;
            *value = (uint64_t)parsed;
            found = true;
        }
        token = end;
    }
    return found ? 1 : 0;
}

inline bool parse_compiler_timing_line(const char* line, LambdaCompilerTiming* out, bool js) {
    if (!line || !out || strncmp(line,"COMPILER_TIMING ",16)) return false;
    uint64_t schema = 0;
    if (lambda_timing_field(line,"schema=",&schema) != 1 || (schema != 1 && !(js && schema == 2))) return false;
    bool detailed = !js || schema == 2;
    uint64_t collect = 0, captures = 0, environment = 0, infer = 0, forward = 0;
    LambdaCompilerTiming parsed = *out;
    struct Field { const char* key; uint64_t* value; bool required; };
    Field fields[] = {
        {"parse_us=",&parsed.parse_us,true}, {"ast_build_us=",&parsed.ast_build_us,true},
        {"bind_us=",&parsed.bind_us,detailed}, {"validate_us=",&parsed.validate_us,true},
        {"index_us=",&parsed.index_us,detailed},
        {js ? "imports_us=" : "analysis_us=",&parsed.analysis_us,js},
        {"plan_us=",&parsed.plan_us,false}, {"mir_lower_us=",&parsed.mir_lower_us,true},
        {js ? "finalize_us=" : "emitter_finalize_us=",&parsed.emitter_finalize_us,js && detailed},
        {js ? "prelink_us=" : "module_finalize_us=",&parsed.module_finalize_us,detailed},
        {"link_us=",&parsed.link_us,true},
        {"collect_us=",&collect,js && detailed}, {"captures_us=",&captures,js && detailed},
        {"env_layout_us=",&environment,js && detailed}, {"infer_us=",&infer,js && detailed},
        {"forward_declare_us=",&forward,js && detailed},
        {"build_transpile_us=",&parsed.build_transpile_us,true},
        {"compile_peak_rss_bytes=",&parsed.compile_peak_rss_bytes,false},
    };
    for (Field& field : fields) {
        int present = lambda_timing_field(line,field.key,field.value);
        if (present < 0 || (!present && field.required)) return false;
        if (!present) *field.value = 0;
    }
    // the JS pass breakdown maps to the common corpus planning column.
    if (js) {
        parsed.plan_us = 0;
        uint64_t phases[] = {collect, captures, environment, infer, forward};
        for (uint64_t elapsed : phases) {
            if (elapsed > UINT64_MAX - parsed.plan_us) return false;
            parsed.plan_us += elapsed;
        }
    }
    parsed.valid = 1;
    *out = parsed;
    return true;
}

inline bool parse_lambda_timing_line(const char* line, LambdaCompilerTiming* out) {
    return parse_compiler_timing_line(line, out, false);
}

inline bool parse_js_timing_line(const char* line, LambdaCompilerTiming* out) {
    return parse_compiler_timing_line(line, out, true);
}

inline bool parse_lambda_volume_line(const char* line, LambdaCompilerTiming* out) {
    if (!line || !out) return false;
    unsigned long long modules = 0, functions = 0, insns = 0;
    int schema = 0;
    char sample_id[1024], test_name[256];
    int matched = sscanf(line, "MIR_VOLUME schema=%d sample_id=%1023s test_name=%255s modules=%llu functions=%llu insns=%llu",
                         &schema, sample_id, test_name, &modules, &functions, &insns);
    if (matched != 6) {
        matched = sscanf(line, "MIR_VOLUME schema=%d modules=%llu functions=%llu insns=%llu",
                         &schema, &modules, &functions, &insns);
    }
    if ((matched != 6 && matched != 4) || schema != 1) return false;
    out->mir_module_count = modules;
    out->mir_function_count = functions;
    out->mir_insn_count = insns;
    return true;
}
