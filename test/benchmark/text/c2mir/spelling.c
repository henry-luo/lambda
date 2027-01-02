/* Native C2MIR spelling check. Reuse the text suite's UTF-8, file and JSON helpers. */
#include "jq_value.h"
#include "../../c2mir/bench_clock.h"

extern void *calloc(unsigned long, unsigned long);

typedef struct {
    Str **words;
    unsigned mask;
} Dictionary;

static Str **word_slot(Dictionary *dict, const char *word, int len) {
    unsigned hash = 2166136261u;
    for (int i = 0; i < len; i++) hash = (hash ^ (unsigned char) word[i]) * 16777619u;
    unsigned slot = hash & dict->mask;
    for (;;) {
        Str *s = dict->words[slot];
        if (!s || (s->len == len && !memcmp(s->data, word, len))) return &dict->words[slot];
        slot = (slot + 1) & dict->mask;
    }
}

static void insert_word(Dictionary *dict, Str *word) {
    *word_slot(dict, word->data, word->len) = word;
}

static int load_dictionary(Dictionary *dict, const char *data) {
    /* one entry per token plus the two local words, at most half full */
    unsigned count = 3, capacity = 1;
    for (const char *p = data; *p; p++)
        if (*p == ';' || *p == '|' || *p == '\n') count++;
    while (capacity < 2 * count) capacity *= 2;
    dict->words = (Str **) calloc(capacity, sizeof(Str *));
    if (!dict->words) return 0;
    dict->mask = capacity - 1;
    insert_word(dict, v_str(str_cstr("Lambda")));
    insert_word(dict, v_str(str_cstr("Radiant")));

    /* semicolon appends to the previous word. An explicit prefix counts
       Unicode code points. A pipe or line break starts a literal word. */
    Buf word = {0, 0, 0};
    Str *previous = 0;
    const char *p = data;
    while (*p) {
        const char *start = p;
        while (*p && *p != ';' && *p != '|' && *p != '\n') p++;
        if (!previous) word.len = 0;
        else {
            const char *q = start;
            int prefix = 0;
            while (q < p && *q >= '0' && *q <= '9') prefix = prefix * 10 + (*q++ - '0');
            if (q < p && *q == ',') {
                word.len = str_byte_offset(previous, prefix);
                start = q + 1;
            }
        }
        buf_add(&word, start, (int) (p - start));
        Str *entry = v_str(str_new(word.data, word.len));
        insert_word(dict, entry);
        previous = *p == ';' ? entry : 0;
        if (*p) p++;
    }
    free(word.data);
    return 1;
}

static int letter(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static int known_word(Dictionary *dict, const char *word, int len, Buf *lower) {
    if (*word_slot(dict, word, len)) return 1;
    /* only all-caps and initial-capital words can fall back to lowercase */
    if (word[0] < 'A' || word[0] > 'Z') return 0;
    int caps = 1, title = 1;
    lower->len = 0;
    for (int i = 0; i < len; i++) {
        char c = word[i];
        if (c >= 'A' && c <= 'Z') {
            if (i) title = 0;
            c += 'a' - 'A';
        } else if (c != '\'') caps = 0;
        buf_addc(lower, c);
    }
    return (caps || title) && *word_slot(dict, lower->data, len);
}

int main(void) {
    int n, text_len, json_len;
    char *data = read_file("lmd/package/doc/spelling/data/en-US.dict", &n);
    char *text = read_file("test/benchmark/text/spelling_document.txt", &text_len);
    char *json = read_file("test/benchmark/text/spelling_expected.json", &json_len);
    Dictionary dict = {0, 0};
    int status = 1;
    if (!data || !text || !json || !load_dictionary(&dict, data)) goto cleanup;
    V expected = json_parse(json, json_len);
    if (jq_err_set || v_type(expected) != T_ARRAY) goto cleanup;
    V word = str_cstr("word"), start = str_cstr("start"), end = str_cstr("end");

    double started = c2mir_now_ms();
    int checked = 0;
    V issues = arr_new(0);
    Buf lower = {0, 0, 0};
    for (int i = 0; i < text_len;) {
        if (!letter(text[i])) { i++; continue; }
        int pos = i++;
        /* the shared document is ASCII, so byte and character offsets agree */
        while (letter(text[i]) || (text[i] == '\'' && letter(text[i + 1]))) i++;
        checked++;
        if (known_word(&dict, text + pos, i - pos, &lower)) continue;
        V issue = obj_new(3);
        obj_put(issue, word, str_new(text + pos, i - pos));
        obj_put(issue, start, v_num(pos));
        obj_put(issue, end, v_num(i));
        arr_push(issues, issue);
    }
    double elapsed = c2mir_now_ms() - started;
    free(lower.data);
    if (checked != 7110 || !v_equal(issues, expected)) goto cleanup;
    printf("spelling: CHECKED:%d ISSUES:%d\n", checked, v_arr(issues)->len);
    printf("__TIMING__:%.6f\n", elapsed);
    status = 0;
cleanup:
    free(dict.words);
    free(data);
    free(json);
    free(text);
    gc_sweep();
    return status;
}
