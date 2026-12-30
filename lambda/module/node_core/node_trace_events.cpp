#include "node_trace_events.hpp"
#include "../../jube/jube_registry.h"
#include "lib/log.h"
#include "lib/escape.h"
#include "lib/str.h"
#include "lib/strbuf.h"
#include "lib/time_util.h"

#include <cstring>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

// only the CLI trace categories feed the async-event sink.
static const JubeHostAPI* node_trace_host = NULL;

static Item node_trace_root_value(const uint64_t* slot) {
    return (Item){.item = slot ? *slot : 0};
}

static NodeTraceState* node_trace_state(void) {
    void* session = jube_node_runtime_current_session();
    return session ? jube_node_trace_state_ensure(session) : NULL;
}

static void node_trace_copy_cstr(char* dst, int dst_size, const char* src, int src_len) {
    if (!dst || dst_size <= 0) return;
    if (!src) src = "";
    if (src_len < 0) src_len = (int)strlen(src);
    if (src_len >= dst_size) src_len = dst_size - 1;
    str_copy(dst, dst_size, src, src_len);
}

static char* node_trace_copy_chars(const char* src, int src_len) {
    if (!src) return mem_strdup("", MEM_CAT_SYSTEM);
    if (src_len < 0) src_len = (int)strlen(src);
    return mem_dup_n(src, (size_t)src_len, MEM_CAT_SYSTEM);
}

static int node_trace_category_count(const NodeTraceState* state) {
    return state && state->categories ? state->categories->length : 0;
}

static NodeTraceCategory* node_trace_category_at(const NodeTraceState* state, int index) {
    return state && state->categories && index >= 0 && index < state->categories->length
        ? (NodeTraceCategory*)arraylist_get(state->categories, index) : NULL;
}

static int node_trace_event_count(const NodeTraceState* state) {
    return state && state->events ? state->events->length : 0;
}

static NodeTraceEvent* node_trace_event_at(const NodeTraceState* state, int index) {
    return state && state->events && index >= 0 && index < state->events->length
        ? (NodeTraceEvent*)arraylist_get(state->events, index) : NULL;
}

static void node_trace_release_categories(NodeTraceState* state) {
    if (!state || !state->categories) return;
    for (int i = 0; i < state->categories->length; i++) {
        NodeTraceCategory* category = node_trace_category_at(state, i);
        if (!category) continue;
        mem_free(category->name);
        mem_free(category);
    }
    arraylist_free(state->categories);
    state->categories = NULL;
}

static void node_trace_release_events(NodeTraceState* state) {
    if (!state || !state->events) return;
    for (int i = 0; i < state->events->length; i++) {
        NodeTraceEvent* event = node_trace_event_at(state, i);
        if (!event) continue;
        mem_free(event->cat);
        mem_free(event->name);
        mem_free(event);
    }
    arraylist_free(state->events);
    state->events = NULL;
}

static bool node_trace_copy_value_string(Item value, char* out, int out_size,
                                         int* out_length) {
    if (out_length) *out_length = 0;
    if (!node_trace_host || !node_trace_host->value || !out || out_size <= 0 ||
            node_trace_host->value->kind(value) != JUBE_VALUE_STRING ||
            !node_trace_host->value->string_length ||
            !node_trace_host->value->string_bytes) {
        return false;
    }
    size_t source_length = node_trace_host->value->string_length(value);
    const uint8_t* source = node_trace_host->value->string_bytes(value);
    if (!source && source_length > 0) return false;
    int copied = source_length >= (size_t)out_size ? out_size - 1 : (int)source_length;
    str_copy(out, out_size, (const char*)source, (size_t)copied);
    if (out_length) *out_length = copied;
    return true;
}

static bool node_trace_category_matches(const char* enabled, const char* category) {
    if (!enabled || !enabled[0] || !category || !category[0]) return false;
    if (strcmp(enabled, category) == 0) return true;
    if (strcmp(enabled, "node") == 0 && strncmp(category, "node.", 5) == 0) return true;
    return strcmp(enabled, "*") == 0;
}

static int node_trace_find_category(NodeTraceState* state, const char* name) {
    if (!state || !name) return -1;
    for (int i = 0; i < node_trace_category_count(state); i++) {
        NodeTraceCategory* category = node_trace_category_at(state, i);
        if (category && category->name && strcmp(category->name, name) == 0) return i;
    }
    return -1;
}

static void node_trace_add_category(NodeTraceState* state, const char* name) {
    if (!state || !name || !name[0]) return;
    if (node_trace_find_category(state, name) >= 0) return;
    if (!state->categories) {
        state->categories = arraylist_new(4);
        if (!state->categories) return;
    }
    NodeTraceCategory* category =
        (NodeTraceCategory*)mem_calloc(1, sizeof(NodeTraceCategory), MEM_CAT_SYSTEM);
    if (!category) return;
    category->name = node_trace_copy_chars(name, -1);
    if (!category->name || !arraylist_append(state->categories, category)) {
        mem_free(category->name);
        mem_free(category);
        return;
    }
}

static void node_trace_add_categories_from_chars(NodeTraceState* state, const char* chars,
                                                 int len) {
    if (!state || !chars || len <= 0) return;
    int start = 0;
    for (int i = 0; i <= len; i++) {
        if (i == len || chars[i] == ',') {
            int end = i;
            while (start < end && (chars[start] == ' ' || chars[start] == '\t')) start++;
            while (end > start && (chars[end - 1] == ' ' || chars[end - 1] == '\t')) end--;
            if (end > start) {
                char name[64];
                node_trace_copy_cstr(name, (int)sizeof(name), chars + start, end - start);
                node_trace_add_category(state, name);
            }
            start = i + 1;
        }
    }
}

static void node_trace_init_from_exec_argv(NodeTraceState* state) {
    if (!state || state->initialized) return;
    state->initialized = true;
    if (!node_trace_host || !node_trace_host->node || !node_trace_host->node->runtime ||
            !node_trace_host->node->runtime->session_process || !node_trace_host->value ||
            !node_trace_host->value->property_get || !node_trace_host->value->array_length ||
            !node_trace_host->value->array_get || !node_trace_host->value->string_length ||
            !node_trace_host->value->string_bytes || !node_trace_host->value->kind ||
            !node_trace_host->value->string_from_utf8_n || !node_trace_host->node->roots ||
            !node_trace_host->node->roots->root_frame_begin ||
            !node_trace_host->node->roots->root_frame_take_slot ||
            !node_trace_host->node->roots->root_frame_end) {
        return;
    }
    void* session = jube_node_runtime_current_session();
    if (!session) return;
    JubeRootFrame frame = {};
    if (!node_trace_host->node->roots->root_frame_begin(&frame, 3)) return;
    uint64_t* process_root = node_trace_host->node->roots->root_frame_take_slot(&frame);
    uint64_t* key_root = node_trace_host->node->roots->root_frame_take_slot(&frame);
    uint64_t* argv_root = node_trace_host->node->roots->root_frame_take_slot(&frame);
    if (!process_root || !key_root || !argv_root) {
        node_trace_host->node->roots->root_frame_end(&frame);
        return;
    }
    *process_root = node_trace_host->node->runtime->session_process(session).item;
    *key_root = node_trace_host->value->string_from_utf8_n("execArgv", 8).item;
    *argv_root = node_trace_host->value->property_get(node_trace_root_value(process_root),
                                                       node_trace_root_value(key_root)).item;
    Item argv = node_trace_root_value(argv_root);
    if (node_trace_host->value->kind(argv) == JUBE_VALUE_ARRAY) {
        int64_t length = node_trace_host->value->array_length(argv);
        for (int64_t i = 0; i < length; i++) {
            Item arg = node_trace_host->value->array_get(argv, i);
            char text[4096];
            int text_length = 0;
            if (!node_trace_copy_value_string(arg, text, (int)sizeof(text), &text_length)) {
                continue;
            }
            const char* prefix = "--trace-event-categories=";
            int prefix_length = (int)strlen(prefix);
            if (text_length > prefix_length &&
                    memcmp(text, prefix, (size_t)prefix_length) == 0) {
                node_trace_add_categories_from_chars(state, text + prefix_length,
                    text_length - prefix_length);
            } else if (text_length == 24 &&
                    memcmp(text, "--trace-event-categories", 24) == 0 && i + 1 < length) {
                Item next = node_trace_host->value->array_get(argv, i + 1);
                char next_text[4096];
                int next_length = 0;
                if (node_trace_copy_value_string(next, next_text, (int)sizeof(next_text),
                                                 &next_length)) {
                    node_trace_add_categories_from_chars(state, next_text, next_length);
                }
                i++;
            }
        }
    }
    node_trace_host->node->roots->root_frame_end(&frame);
}

static bool node_trace_is_category_enabled_cstr(const char* category) {
    NodeTraceState* state = node_trace_state();
    if (!state) return false;
    node_trace_init_from_exec_argv(state);
    for (int i = 0; i < node_trace_category_count(state); i++) {
        NodeTraceCategory* enabled = node_trace_category_at(state, i);
        if (enabled && node_trace_category_matches(enabled->name, category)) {
            return true;
        }
    }
    return false;
}

static void node_trace_append_json_string(StrBuf* sb, const char* chars) {
    const char* value = chars ? chars : "";
    escape_append_json_string(sb, value, strlen(value), true, false);
}

void node_trace_events_emit_async_hooks_init(const char* type_chars, int type_len,
                                             int64_t async_id, int64_t trigger_id) {
    (void)trigger_id;
    NodeTraceState* state = node_trace_state();
    if (!state || !node_trace_is_category_enabled_cstr("node.async_hooks")) return;
    if (!state->events) {
        state->events = arraylist_new(16);
        if (!state->events) return;
    }
    NodeTraceEvent* event =
        (NodeTraceEvent*)mem_calloc(1, sizeof(NodeTraceEvent), MEM_CAT_SYSTEM);
    if (!event) return;
    event->cat = node_trace_copy_chars("node,node.async_hooks", -1);
    event->name = node_trace_copy_chars(type_chars, type_len);
    if (!event->cat || !event->name || !arraylist_append(state->events, event)) {
        mem_free(event->cat);
        mem_free(event->name);
        mem_free(event);
        return;
    }
    event->ph = 'b';
    event->ts = time_now_us();
    event->id = async_id;
    event->has_id = true;
    state->file_written = false;
}

void node_trace_events_flush(void) {
    NodeTraceState* state = node_trace_state();
    if (!state) return;
    node_trace_init_from_exec_argv(state);
    int event_count = node_trace_event_count(state);
    if (state->file_written || event_count <= 0) return;
    FILE* file = fopen("node_trace.1.log", "wb");
    if (!file) {
        log_error("node-trace-events: failed to open node_trace.1.log");
        return;
    }
    StrBuf* sb = strbuf_new();
    if (!sb) {
        fclose(file);
        return;
    }
    strbuf_append_str_n(sb, "{\"traceEvents\":[", 16);
#ifdef _WIN32
    long pid = (long)GetCurrentProcessId();
#else
    long pid = (long)getpid();
#endif
    bool first_event = true;
    for (int i = 0; i < event_count; i++) {
        NodeTraceEvent* event = node_trace_event_at(state, i);
        if (!event || !event->cat || !event->name) continue;
        if (!first_event) strbuf_append_char(sb, ',');
        first_event = false;
        strbuf_append_str_n(sb, "{\"pid\":", 7);
        strbuf_append_int64(sb, (int64_t)pid);
        strbuf_append_str_n(sb, ",\"tid\":0,\"ts\":", 14);
        strbuf_append_int64(sb, (int64_t)event->ts);
        strbuf_append_str_n(sb, ",\"ph\":\"", 7);
        strbuf_append_char(sb, event->ph);
        strbuf_append_str_n(sb, "\",\"cat\":", 8);
        node_trace_append_json_string(sb, event->cat);
        strbuf_append_str_n(sb, ",\"name\":", 8);
        node_trace_append_json_string(sb, event->name);
        if (event->has_id) {
            char id_buffer[32];
            snprintf(id_buffer, sizeof(id_buffer), "0x%llx", (long long)event->id);
            strbuf_append_str_n(sb, ",\"id\":", 6);
            node_trace_append_json_string(sb, id_buffer);
        }
        strbuf_append_str_n(sb, ",\"args\":{}}", 11);
    }
    strbuf_append_str_n(sb, "]}", 2);
    fwrite(sb->str, 1, sb->length, file);
    fclose(file);
    strbuf_free(sb);
    state->file_written = true;
}

int node_trace_events_init(const JubeHostAPI* host) {
    if (!host || !host->node || !host->node->runtime || !host->node->roots ||
            !host->node->roots->root_frame_begin ||
            !host->node->roots->root_frame_take_slot ||
            !host->node->roots->root_frame_end || !host->value ||
            !host->value->is_array) return -1;
    node_trace_host = host;
    return 0;
}

void node_trace_events_shutdown(void) {
    node_trace_host = NULL;
}

void node_trace_events_runtime_reset(void* session) {
    NodeTraceState* state = jube_node_trace_state(session);
    if (!state) return;
    node_trace_release_categories(state);
    node_trace_release_events(state);
    state->initialized = false;
    state->file_written = false;
}

void node_trace_events_runtime_detach(void* session) {
    NodeTraceState* state = jube_node_trace_state(session);
    if (!state) return;
    node_trace_release_categories(state);
    node_trace_release_events(state);
    memset(state, 0, sizeof(*state));
}
