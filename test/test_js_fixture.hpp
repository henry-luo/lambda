#pragma once

#include <cstdio>
#include <cstring>
#include "lib/shell.h"

// A document, permission policy or Jube profile belongs to a single process.
struct JsFixtureOptions {
    char html_path[1024] = {};
    bool permission = false;
    char module_path[512] = {};

    bool needs_process() const { return html_path[0] || permission || module_path[0]; }
};

static void read_js_fixture_options(const char* dir, const char* base,
        const char* script_path, JsFixtureOptions* test) {
    int size = snprintf(test->html_path, sizeof(test->html_path), "%s/%s.html", dir, base);
    if (size < 0 || size >= (int)sizeof(test->html_path) || access(test->html_path, F_OK) != 0)
        test->html_path[0] = '\0';
    FILE* file = fopen(script_path, "r");
    if (!file) return;
    char line[512];
    const char* document_prefix = "// @document ";
    const char* module_prefix = "// @test-module-path ";
    for (int line_count = 0; line_count < 8 && fgets(line, sizeof(line), file); line_count++) {
        if (strncmp(line, document_prefix, strlen(document_prefix)) == 0) {
            const char* value = line + strlen(document_prefix);
            size_t value_len = strcspn(value, "\r\n");
            if (!test->html_path[0] && value_len > 0) {
                size = snprintf(test->html_path, sizeof(test->html_path), "%s/%.*s",
                    dir, (int)value_len, value);
                if (size < 0 || size >= (int)sizeof(test->html_path) || access(test->html_path, F_OK) != 0)
                    test->html_path[0] = '\0';
            }
        } else if (strncmp(line, "// @test-permission", 19) == 0) {
            test->permission = true;
        } else if (strncmp(line, module_prefix, strlen(module_prefix)) == 0) {
            const char* value = line + strlen(module_prefix);
            size_t value_len = strcspn(value, "\r\n");
            if (value_len > 0 && value_len < sizeof(test->module_path)) {
                memcpy(test->module_path, value, value_len);
                test->module_path[value_len] = '\0';
            }
        }
    }
    fclose(file);
}

static ShellResult run_js_fixture(const char* script_path, bool permission,
        const char* module_path, const char* html_path, const char* backend_value) {
    const char* args[8] = {LAMBDA_EXE, "js", script_path};
    int arg_count = 3;
    if (permission) args[arg_count++] = "--permission";
    if (html_path && html_path[0]) {
        args[arg_count++] = "--document";
        args[arg_count++] = html_path;
    }
    args[arg_count++] = "--no-log";
    args[arg_count] = NULL;

    ShellEnvEntry env[3] = {};
    ShellOptions options = {};
    size_t env_count = 0;
    if (backend_value) {
        env[env_count].key = "JS_EXEC_BACKEND";
        env[env_count].value = backend_value;
        env_count++;
    }
    if (module_path && module_path[0]) {
        env[env_count].key = "JUBE_MODULE_PATH";
        env[env_count].value = module_path;
        env_count++;
    }
    if (env_count > 0) options.env = env;
    return shell_exec(LAMBDA_EXE, args,
        options.env ? &options : NULL);
}
