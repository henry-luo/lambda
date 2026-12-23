#include "../lambda-data.hpp"
#include "security_context.h"
#include "context_capsule.h"
#include "heap_api.h"
#include "lambda-error.h"
#include "lambda-root-frame.hpp"
#include "lib/hashmap.h"
#include "lib/hashmap_helpers.h"
#include "lib/strbuf.h"
#include "lib/memtrack.h"
#include "lib/ownership.hpp"
#include "lib/url.h"
#include "lib/path_str.h"
#include "lambda/io/target.h"
#include "lambda/core/lambda-path.h"
#include <string.h>

extern __thread EvalContext* context;

static const uint32_t security_capsule_owner = 0x53414645; // SAFE
static const ContextCapsuleOps security_capsule_ops = {
    "security-io", CONTEXT_CAPSULE_LIFETIME_CONTEXT, sizeof(SecurityIOClient), nullptr, nullptr, nullptr
};

const SecurityIOClient* eval_context_security_io(EvalContext* owner) {
    return (const SecurityIOClient*)context_capsule_extension(owner, security_capsule_owner, 1);
}

const SecurityIOClient* lambda_current_security_io(void) {
    return eval_context_security_io(context);
}

bool eval_context_bind_security_directory(EvalContext* owner, const char* directory) {
    if (!eval_context_security_io(owner) || !directory || strnlen(directory, 4096) >= 4096 ||
            context_capsule_extension(owner, security_capsule_owner, 3)) return false;
#ifdef _WIN32
    if (!path_str_win32_is_absolute(directory)) return false;
#else
    if (!path_str_posix_is_absolute(directory)) return false;
#endif
    StrBuf* base = strbuf_create(directory);
    if (!base) return false;
    if (!base->length || (base->str[base->length - 1] != '/' && base->str[base->length - 1] != '\\'))
        strbuf_append_char(base, '/');
    char* binding = mem_strdup(base->str, MEM_CAT_EVAL); strbuf_free(base);
    static const ContextCapsuleOps ops = {"security-working-directory", CONTEXT_CAPSULE_LIFETIME_CONTEXT,
        0, nullptr, nullptr, nullptr};
    if (binding && context_capsule_extension_install(owner, security_capsule_owner, 3, binding, &ops)) return true;
    mem_free(binding); return false;
}
const char* eval_context_security_directory(EvalContext* owner) {
    return (const char*)context_capsule_extension(owner, security_capsule_owner, 3);
}
Url* eval_context_current_directory(EvalContext* owner) {
    const char* directory = eval_context_security_directory(owner);
    return directory ? url_parse_path_or_url(directory, nullptr) : get_current_dir();
}

void* lambda_local_path_for_provider(Path* path) {
    Target* target = item_to_target((uint64_t)(uintptr_t)path, nullptr);
    if (!target) return nullptr;
    Url* cwd = context ? (Url*)context->cwd : nullptr;
    StrBuf* result = (StrBuf*)target_to_local_path(target, cwd);
    target_free(target);
    if (result && lambda_current_security_io() && !path_is_absolute(path)) {
        // The broker accepts a normalized name beneath the caller's admitted root.
        size_t capacity = result->length + 3;
        char* normalized = (char*)mem_alloc(capacity, MEM_CAT_TEMP);
        int length = -1;
        if (normalized) {
#ifdef _WIN32
            length = path_str_normalize_lexical_win32(result->str, normalized, (int)capacity, false);
#else
            length = path_str_normalize_lexical_posix(result->str, normalized, (int)capacity, false);
#endif
        }
        strbuf_free(result);
        result = length >= 0 ? strbuf_create(normalized) : nullptr;
        if (normalized) mem_free(normalized);
    }
    return result;
}

struct SecurityPathEntry {
    char* key;
    size_t length;
    uint64_t* root;
};
struct SecurityPathCache {
    EvalContext* owner;
    HashMap* entries;
    SecurityAuthorityStamp stamp;
};

static uint64_t security_path_hash(const void* item, uint64_t seed0, uint64_t seed1) {
    const SecurityPathEntry* entry = (const SecurityPathEntry*)item;
    return hashmap_hash_bytes(entry->key, entry->length, seed0, seed1);
}
static int security_path_compare(const void* a, const void* b, void*) {
    const SecurityPathEntry* left = (const SecurityPathEntry*)a;
    const SecurityPathEntry* right = (const SecurityPathEntry*)b;
    if (left->length != right->length) return left->length < right->length ? -1 : 1;
    return memcmp(left->key, right->key, left->length);
}
static void security_path_clear(void* data) {
    SecurityPathCache* cache = (SecurityPathCache*)data;
    size_t iter = 0;
    void* value;
    while (hashmap_iter(cache->entries, &iter, &value)) {
        SecurityPathEntry* entry = (SecurityPathEntry*)value;
        heap_unregister_gc_root_for(cache->owner, entry->root);
        mem_free(entry->root); mem_free(entry->key);
    }
    hashmap_clear(cache->entries, false);
    cache->stamp = {};
}
static void security_path_destroy(void* data) {
    SecurityPathCache* cache = (SecurityPathCache*)data;
    security_path_clear(cache);
    hashmap_free(cache->entries); mem_free(cache);
}
static bool security_stamp_equal(const SecurityAuthorityStamp* a, const SecurityAuthorityStamp* b) {
    return a->session == b->session && a->epoch == b->epoch;
}
static SecurityPathCache* security_path_cache(const SecurityAuthorityStamp* stamp) {
    if (!context || !stamp || !stamp->session || !stamp->epoch) return nullptr;
    SecurityPathCache* cache = (SecurityPathCache*)context_capsule_extension(context, security_capsule_owner, 2);
    if (!cache) {
        cache = (SecurityPathCache*)mem_calloc(1, sizeof(*cache), MEM_CAT_EVAL);
        if (!cache) return nullptr;
        cache->owner = context;
        cache->entries = hashmap_new(sizeof(SecurityPathEntry), 16, 0, 0,
            security_path_hash, security_path_compare, nullptr, nullptr);
        static const ContextCapsuleOps ops = {"security-path-snapshots", CONTEXT_CAPSULE_LIFETIME_REALM,
            0, nullptr, security_path_clear, security_path_destroy};
        if (!cache->entries || !context_capsule_extension_install(context,
                security_capsule_owner, 2, cache, &ops)) {
            if (cache->entries) hashmap_free(cache->entries);
            mem_free(cache); return nullptr;
        }
    }
    if (!security_stamp_equal(&cache->stamp, stamp)) {
        security_path_clear(cache);
        cache->stamp = *stamp;
    }
    return cache;
}

bool lambda_security_path_cache_get(Path* path, const SecurityAuthorityStamp* stamp, uint64_t* value) {
    SecurityPathCache* cache = security_path_cache(stamp);
    if (!cache || !path || !value) return false;
    StrBuf* key = strbuf_new();
    if (!key) return false;
    path_to_string(path, key);
    SecurityPathEntry query = {key->str, key->length, nullptr};
    const SecurityPathEntry* entry = (const SecurityPathEntry*)hashmap_get(cache->entries, &query);
    if (entry) *value = *entry->root;
    strbuf_free(key);
    return entry != nullptr;
}

bool lambda_security_path_cache_store(Path* path, const SecurityAuthorityStamp* stamp, uint64_t value) {
    if (!path || !stamp) { set_runtime_error(ERR_INVALID_STATE, "invalid path snapshot request"); return false; }
    SecurityAuthorityStamp current;
    if (!security_io_authority_stamp(lambda_current_security_io(), &current, nullptr) ||
            !security_stamp_equal(stamp, &current)) {
        set_runtime_error(ERR_FILE_ACCESS_DENIED, "path authority changed during acquisition");
        return false;
    }
    SecurityPathCache* cache = security_path_cache(stamp);
    if (!cache || !path) { set_runtime_error(ERR_OUT_OF_MEMORY, "path snapshot cache allocation failed"); return false; }
    StrBuf* key = strbuf_new();
    if (!key) { set_runtime_error(ERR_OUT_OF_MEMORY, "path snapshot key allocation failed"); return false; }
    path_to_string(path, key);
    SecurityPathEntry query = {key->str, key->length, nullptr};
    const SecurityPathEntry* existing = (const SecurityPathEntry*)hashmap_get(cache->entries, &query);
    if (existing) { *existing->root = value; strbuf_free(key); return true; }
    if (hashmap_count(cache->entries) >= SECURITY_IO_DIRECTORY_LIMIT) {
        strbuf_free(key); set_runtime_error(ERR_IO_ERROR, "path snapshot cache entry limit exceeded"); return false;
    }
    {
        lam::Temp<char> owned_key(mem_strdup(key->str, MEM_CAT_EVAL));
        lam::Temp<uint64_t> owned_slot((uint64_t*)mem_alloc(sizeof(uint64_t), MEM_CAT_EVAL));
        SecurityPathEntry entry = {owned_key.get(), key->length, owned_slot.get()};
        strbuf_free(key);
        if (owned_key && owned_slot) {
            *owned_slot = value;
            PendingPersistentRoot root(cache->owner, owned_slot.get());
            if (root.valid()) {
                hashmap_set(cache->entries, &entry);
                if (!hashmap_oom(cache->entries)) {
                    root.commit();
                    owned_key.release();
                    owned_slot.release();
                    return true;
                }
            }
        }
    }
    set_runtime_error(ERR_OUT_OF_MEMORY, "path snapshot root allocation failed");
    return false;
}

bool eval_context_bind_security_io(EvalContext* owner, const SecurityIOClient* client) {
    if (!owner || !client || client->version != 1 || !client->read || !client->write ||
        eval_context_security_io(owner)) return false;
    SecurityIOClient* binding = (SecurityIOClient*)mem_alloc(sizeof(*binding), MEM_CAT_EVAL);
    if (!binding) return false;
    *binding = *client;
    if (context_capsule_extension_install(owner, security_capsule_owner, 1, binding, &security_capsule_ops)) return true;
    mem_free(binding);
    return false;
}
