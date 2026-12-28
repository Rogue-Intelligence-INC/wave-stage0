#include "wave.h"
#include "intrinsic.h"

#include <stdlib.h>
#include <string.h>

#define WAVE_MAX_SRC (1u << 20)
#define WAVE_MAX_INC 64

static char **g_seen;
static int g_seen_cap;
static int g_nseen;

static char *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) die("cannot open %s", path);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = xmalloc((size_t)sz + 1);
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) die("read failed %s", path);
    fclose(f);
    buf[sz] = 0;
    *n = (size_t)sz;
    return buf;
}

static int file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static void dir_of(const char *path, char *dir, size_t cap) {
    const char *slash = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    const char *p = slash;
    if (bslash && (!p || bslash > p)) p = bslash;
    if (!p) {
        strncpy(dir, ".", cap - 1);
        dir[cap - 1] = 0;
        return;
    }
    size_t n = (size_t)(p - path);
    if (n >= cap) n = cap - 1;
    memcpy(dir, path, n);
    dir[n] = 0;
}

static int seen_path(const char *path) {
    for (int i = 0; i < g_nseen; i++) {
        if (strcmp(g_seen[i], path) == 0) return 1;
    }
    return 0;
}

static void add_seen(const char *path) {
    if (g_nseen >= g_seen_cap) {
        g_seen_cap = g_seen_cap ? g_seen_cap * 2 : 16;
        g_seen = realloc(g_seen, (size_t)g_seen_cap * sizeof(*g_seen));
        if (!g_seen) die("out of memory");
    }
    g_seen[g_nseen++] = xstrdup(path);
}

static int resolve_use(const char *from, const char *spec, char *out, size_t cap) {
    char dir[512];
    dir_of(from, dir, sizeof(dir));
    snprintf(out, cap, "%s/%s", dir, spec);
    if (file_exists(out)) return 1;
    snprintf(out, cap, "%s/%s.wave", dir, spec);
    if (file_exists(out)) return 1;
    snprintf(out, cap, "%s", spec);
    if (file_exists(out)) return 1;
    snprintf(out, cap, "%s.wave", spec);
    if (file_exists(out)) return 1;
    return 0;
}

static void append_src(char **dst, size_t *n, size_t *cap, const char *s, size_t m) {
    if (*n + m + 1 > *cap) {
        while (*n + m + 1 > *cap) *cap *= 2;
        char *p = realloc(*dst, *cap);
        if (!p) die("out of memory");
        *dst = p;
    }
    memcpy(*dst + *n, s, m);
    *n += m;
    (*dst)[*n] = 0;
}

static void expand_file(const char *path, char **dst, size_t *n, size_t *cap);

static void expand_source(const char *path, const char *src, size_t len, char **dst, size_t *n, size_t *cap) {
    size_t i = 0;
    int local = 0;
    const char *kept = NULL;
    while (i < len) {
        size_t line = i;
        local++;
        while (i < len && src[i] != '\n') i++;
        size_t end = i;
        if (i < len && src[i] == '\n') i++;
        size_t p = line;
        while (p < end && (src[p] == ' ' || src[p] == '\t' || src[p] == '\r')) p++;
        if (p + 3 <= end && src[p] == 'u' && src[p + 1] == 's' && src[p + 2] == 'e' &&
            (p + 3 == end || src[p + 3] == ' ' || src[p + 3] == '\t')) {
            char spec[256];
            size_t q = p + 3;
            int m = 0;
            while (q < end && (src[q] == ' ' || src[q] == '\t' || src[q] == '\r')) q++;
            if (q < end && src[q] == '"') {
                q++;
                while (q < end && src[q] != '"' && src[q] != '\r' && m < 255) spec[m++] = src[q++];
            } else {
                while (q < end && src[q] != ' ' && src[q] != '\t' && src[q] != '\r' && src[q] != '#' && m < 255)
                    spec[m++] = src[q++];
            }
            spec[m] = 0;
            if (!spec[0]) die("empty use path in %s", path);
            char resolved[512];
            if (!resolve_use(path, spec, resolved, sizeof(resolved)))
                die("cannot use %s", spec);
            expand_file(resolved, dst, n, cap);
            continue;
        }
        if (!kept) kept = xstrdup(path);
        wave_note_line(kept, local);
        append_src(dst, n, cap, src + line, (end - line) + (end < len ? 1 : 0));
        if (end < len && src[end] == '\n' && (end - line) + 1 > 0) {
            /* newline already included when end < len */
        }
    }
}

static void expand_file(const char *path, char **dst, size_t *n, size_t *cap) {
    size_t len = 0;
    char *src;
    if (seen_path(path)) return;
    add_seen(path);
    src = read_file(path, &len);
    expand_source(path, src, len, dst, n, cap);
    if (*n == 0 || (*dst)[*n - 1] != '\n') append_src(dst, n, cap, "\n", 1);
    free(src);
}

int main(int argc, char **argv) {
    const char *in = NULL, *out = NULL, *native_entry = NULL;
    int fmt = 0;
    int statik = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--list-intrinsics") == 0) {
            for (int k = 0; k < intrinsic_count(); k++) {
                const IntrinsicSpec *sp = intrinsic_at(k);
                printf("%s min=%d max=%d effect=%s ordering=%s%s%s\n",
                       sp->name, sp->min_args, sp->max_args,
                       intrinsic_effect_name(sp->effect_class),
                       intrinsic_ordering_name(sp->ordering),
                       sp->alias ? " alias=" : "",
                       sp->alias ? sp->alias : "");
            }
            return 0;
        }
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) out = argv[++i];
        else if (strcmp(argv[i], "--elf") == 0) fmt = 1;
        else if (strcmp(argv[i], "--pe") == 0) fmt = 2;
        else if (strcmp(argv[i], "--macho") == 0) fmt = 3;
        else if (strcmp(argv[i], "--wave") == 0) fmt = 0;
        else if (strcmp(argv[i], "--static") == 0) statik = 1;
        else if (strcmp(argv[i], "--dynamic") == 0) statik = 0;
        else if (strcmp(argv[i], "--native-entry") == 0 && i + 1 < argc) native_entry = argv[++i];
        else if (argv[i][0] != '-') in = argv[i];
        else die("unknown arg %s", argv[i]);
    }
    if (!in || !out) die("usage: wave0 program.wave -o out.wave [--static|--dynamic] [--elf|--pe|--macho] [--native-entry function]");
    if (native_entry && (!statik || fmt)) die("--native-entry requires --static and Wave output");

    char *src = xmalloc(WAVE_MAX_SRC);
    size_t n = 0, cap = WAVE_MAX_SRC;
    src[0] = 0;
    expand_file(in, &src, &n, &cap);
    Lexer L;
    lex_init(&L, src, n);
    Program *P = parse_program(&L);
    Op *root = rewrite_program(P);
    Image img;
    if (statik) derive_x86_64_static(root, P->field, &img, native_entry);
    else derive_x86_64(root, P->field, &img);
    int rc = fmt == 1 ? emit_elf(out, &img) : fmt == 2 ? emit_pe(out, &img) : fmt == 3 ? emit_macho(out, &img) : emit_wave(out, &img);
    if (rc != 0) die("cannot write %s", out);
    return 0;
}
