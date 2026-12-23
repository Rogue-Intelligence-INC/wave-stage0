#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define OUTCAP 65536

static char root[MAX_PATH];
static char wsl_root[MAX_PATH];
static char wave0[MAX_PATH];
static int failed;

static void die(const char *msg) {
    fprintf(stderr, "%s\n", msg);
    exit(1);
}

static void join(char *dst, const char *a, const char *b) {
    snprintf(dst, MAX_PATH, "%s\\%s", a, b);
}

static void to_wsl(const char *win, char *out) {
    /* C:\Users\... -> /mnt/host/c/Users/... */
    int i = 0, j = 0;
    out[j++] = '/';
    out[j++] = 'm';
    out[j++] = 'n';
    out[j++] = 't';
    out[j++] = '/';
    out[j++] = 'h';
    out[j++] = 'o';
    out[j++] = 's';
    out[j++] = 't';
    out[j++] = '/';
    if (win[0] && win[1] == ':') {
        out[j++] = (char)((win[0] >= 'A' && win[0] <= 'Z') ? win[0] + 32 : win[0]);
        i = 2;
    }
    for (; win[i]; i++) out[j++] = (win[i] == '\\') ? '/' : win[i];
    out[j] = 0;
}

static int read_all(const char *path, unsigned char **buf, size_t *n) {
    FILE *f = fopen(path, "rb");
    long sz;
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    sz = ftell(f);
    if (sz < 0) { fclose(f); return -1; }
    rewind(f);
    *buf = (unsigned char *)malloc((size_t)sz + 1);
    if (!*buf) { fclose(f); return -1; }
    if (fread(*buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(*buf);
        fclose(f);
        return -1;
    }
    fclose(f);
    *n = (size_t)sz;
    return 0;
}

static int write_all(const char *path, const unsigned char *buf, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    if (fwrite(buf, 1, n, f) != n) { fclose(f); return -1; }
    fclose(f);
    return 0;
}

static int files_equal(const char *a, const char *b, size_t *na) {
    unsigned char *ba = NULL, *bb = NULL;
    size_t sa = 0, sb = 0;
    int eq;
    if (read_all(a, &ba, &sa) != 0 || read_all(b, &bb, &sb) != 0) {
        free(ba);
        free(bb);
        return 0;
    }
    eq = (sa == sb) && memcmp(ba, bb, sa) == 0;
    if (na) *na = sa;
    free(ba);
    free(bb);
    return eq;
}

static int drain(HANDLE h, char *out, int cap, int *n) {
    DWORD got;
    int total = 0;
    while (total < cap - 1) {
        if (!ReadFile(h, out + total, (DWORD)(cap - 1 - total), &got, NULL) || got == 0) break;
        total += (int)got;
    }
    out[total] = 0;
    *n = total;
    return 0;
}

static int spawn_capture(char *cmdline, char *out, int cap, int *n, char *err, int errcap, int *errn, DWORD *rc) {
    SECURITY_ATTRIBUTES sa;
    HANDLE rd = NULL, wr = NULL, erd = NULL, ewr = NULL;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    if (!CreatePipe(&erd, &ewr, &sa, 0)) {
        CloseHandle(rd);
        CloseHandle(wr);
        return -1;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(erd, HANDLE_FLAG_INHERIT, 0);

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = wr;
    si.hStdError = ewr;
    ZeroMemory(&pi, sizeof(pi));

    if (!CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, 0, NULL, root, &si, &pi)) {
        CloseHandle(rd);
        CloseHandle(wr);
        CloseHandle(erd);
        CloseHandle(ewr);
        return -1;
    }
    CloseHandle(wr);
    CloseHandle(ewr);
    drain(rd, out, cap, n);
    if (err && errcap > 0) drain(erd, err, errcap, errn);
    else {
        char sink[4096];
        DWORD got;
        while (ReadFile(erd, sink, sizeof(sink), &got, NULL) && got != 0) {
        }
        if (errn) *errn = 0;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, rc);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);
    CloseHandle(erd);
    return 0;
}

static int compile_wave_mode(const char *src, const char *dst, int statik);

static int compile_wave(const char *src, const char *dst, int wave) {
    (void)wave;
    return compile_wave_mode(src, dst, 0);
}

static int compile_wave_mode(const char *src, const char *dst, int statik) {
    char cmd[1024];
    char out[OUTCAP], err[OUTCAP];
    int n = 0, en = 0;
    DWORD rc = 1;
    if (statik)
        snprintf(cmd, sizeof(cmd), "\"%s\" %s --static -o %s", wave0, src, dst);
    else
        snprintf(cmd, sizeof(cmd), "\"%s\" %s --dynamic -o %s", wave0, src, dst);
    if (spawn_capture(cmd, out, OUTCAP, &n, err, OUTCAP, &en, &rc) != 0 || rc != 0) {
        fprintf(stderr, "compile failed %s\n%s%s", src, out, err);
        return -1;
    }
    return 0;
}

static int run_wsl(const char *script, char *out, int cap, int *n, DWORD *rc) {
    char cmd[2048];
    snprintf(cmd, sizeof(cmd), "wsl.exe -e sh -lc \"cd %s; %s\"", wsl_root, script);
    return spawn_capture(cmd, out, cap, n, NULL, 0, NULL, rc);
}

static int run_wave(const char *rel, char *out, int cap, int *n, DWORD *rc) {
    char script[1024];
    snprintf(script, sizeof(script), "chmod +x wave; ./wave %s", rel);
    return run_wsl(script, out, cap, n, rc);
}

static void report(int ok, const char *name, const char *detail) {
    printf("[%s] %-8s %s\n", ok ? "PASS" : "FAIL", name, detail ? detail : "");
    if (!ok) failed++;
}

static int expect_wave_mode(const char *name, const char *src, const char *expect, int statik) {
    char wave[64], detail[256], label[32];
    char got[OUTCAP];
    int n = 0;
    DWORD rc = 1;
    snprintf(label, sizeof(label), "%s%s", statik ? "s_" : "", name);
    snprintf(wave, sizeof(wave), "out/%s.wave", label);
    if (compile_wave_mode(src, wave, statik) != 0) {
        report(0, label, "compile");
        return 0;
    }
    if (run_wave(wave, got, OUTCAP, &n, &rc) != 0) {
        report(0, label, "run");
        return 0;
    }
    snprintf(detail, sizeof(detail), "rc=%lu got=%s", (unsigned long)rc, got);
    report(rc == 0 && n == (int)strlen(expect) && memcmp(got, expect, (size_t)n) == 0, label, detail);
    return 1;
}

static int expect_wave_fail_mode(const char *name, const char *src, int statik) {
    char wave[64], detail[256], label[32];
    char got[OUTCAP];
    int n = 0;
    DWORD rc = 0;
    snprintf(label, sizeof(label), "%s%s", statik ? "s_" : "", name);
    snprintf(wave, sizeof(wave), "out/%s.wave", label);
    if (compile_wave_mode(src, wave, statik) != 0) {
        report(0, label, "compile");
        return 0;
    }
    if (run_wave(wave, got, OUTCAP, &n, &rc) != 0) {
        report(0, label, "run");
        return 0;
    }
    snprintf(detail, sizeof(detail), "rc=%lu got=%s", (unsigned long)rc, got);
    report(rc == 1 && n == 0, label, detail);
    return 1;
}

static int expect_wave(const char *name, const char *src, const char *expect) {
    return expect_wave_mode(name, src, expect, 0);
}

static int load_wave_hello(void) {
    unsigned char *bin = NULL;
    size_t n = 0;
    char got[OUTCAP];
    int gn = 0;
    DWORD rc = 1;
    char detail[256];
    int ok;

    if (read_all("out/hello_a.wave", &bin, &n) != 0) {
        report(0, "wave", "read");
        return 0;
    }
    ok = n > 16 && memcmp(bin, "WAVE", 4) == 0 && bin[4] == 4;
    free(bin);
    if (!ok) {
        report(0, "wave", "header");
        return 0;
    }
    if (run_wave("out/hello_a.wave", got, OUTCAP, &gn, &rc) != 0) {
        report(0, "wave", "load");
        return 0;
    }
    snprintf(detail, sizeof(detail), "rc=%lu got=%s", (unsigned long)rc, got);
    report(rc == 0 && gn == 17 && memcmp(got, "Hello from Wave!\n", 17) == 0, "wave", detail);
    return 1;
}

static int stage0(void) {
    static const struct { const char *name; const char *src; const char *expect; } gates[] = {
        {"hello", "gates/hello.wave", "Hello from Wave!\n"},
        {"assign", "gates/assign.wave", "5\n"},
        {"prec", "gates/prec.wave", "10\n14\n"},
        {"when", "gates/when.wave", "small\nyes\n"},
        {"loop", "gates/loop.wave", "0\n1\n2\n"},
        {"fn", "gates/fn.wave", "30\n"},
        {"rule", "gates/rule.wave", "rule ok\n"},
        {"fact", "gates/fact.wave", "120\n"},
        {"peek", "gates/peek.wave", "65\n"},
        {"buf", "gates/buf.wave", "16\n"},
        {"outnum", "gates/outnum.wave", "42\n"},
        {"file", "gates/file.wave", "OK\n"},
        {"dtype", "gates/dtype.wave", "hi\n"},
        {"str", "gates/str.wave", "Wave\n"},
        {"float", "gates/float.wave", "3.75\n"},
        {"array", "gates/array.wave", "20\n"},
        {"object", "gates/object.wave", "7\n"},
        {"len", "gates/len.wave", "4\n3\n2\n"},
        {"print", "gates/print.wave", "[1, 2, 3]\n{x: 7, y: 8}\n"},
        {"scmp", "gates/scmp.wave", "lt\ngt\nle\npre\n"},
        {"logic", "gates/logic.wave", "and\nor\nshort\nkeep\n"},
        {"emit", "gates/emit.wave", "Wave"},
        {"putch", "gates/putch.wave", "A\n"},
        {"lvalue", "gates/lvalue.wave", "9\n5\n"},
        {"outcat", "gates/outcat.wave", "Wave\n"},
        {"nest", "gates/nest.wave", "110\n"},
        {"gpu", "tests/gpu_rule.wave", "0\n3\n765\n1\n32640\n1\n5625216\n1\n"},
        {"gbuf", "tests/gpu_buf.wave", "0\n3\n765\n32640\n5559680\n1\n"},
        {"gpuloop", "tests/gpu_loop.wave", "0\n3\n765\n32640\n1\n"},
        {"fateloop", "tests/fate_loop.wave", "496\ntick\ncollapsed\n"},
        {"fateoff", "tests/fate_off_loop.wave", "28\n0\n0\n"},
        {"tile", "tests/tile_alloc.wave", "65\n4\nused\n0\n"},
        {"tileheap", "tests/tile_dyn.wave", "Wave\n20\nheap\n"},
        {"use", "tests/lang_use.wave", "42\n"},
        {"db", "tests/lang_db.wave", "7\n2\n0\n1\n1\n"},
        {"pipe", "tests/lang_pipe.wave", "202\n"},
        {"draw", "tests/lang_draw.wave", "255\n128\n64\n"},
        {"gl", "tests/gl_rect.wave", "255\n0\n1\n1\n"},
        {"gui", "tests/lang_gui.wave", "32\n32\n3447003\n"},
        {"keep", "tests/lang_keep.wave", "hit\ndone\n"},
        {"os", "tests/os_probe.wave", "1\n15\n15\ntime\nfreq\n"},
        {"bridge", "tests/os_bridge.wave", "1\n64\n64\n64\n"},
        {"osmem", "tests/os_mem.wave", "reserve\n65\n"},
        {"osbare", "tests/os_bare.wave", "15\n1\n64\n"},
        {"osfate", "tests/os_fate.wave", "1\n1\npixels\n"},
        {"osrules", "tests/os_rules.wave", "15\nadapt\n"},
        {"clipeek", "tests/cli_peek.wave", "64\ntick\n"},
        {"clifs", "tests/cli_fs.wave", "wave\nwave\n2\n1\n"},
        {"shadow", "tests/reg_shadow.wave", "11\n100\n15\n100\n105\n"},
        {"strloop", "tests/reg_strloop.wave", "100000\n0\n"},
        {"negfloat", "tests/reg_negfloat.wave", "-0.5\n-0.125\n-3.75\n0\n"},
        {"intmin", "tests/reg_intmin.wave", "-9223372036854775808\n"},
        {"topret", "tests/reg_topret.wave", "ok\n"},
    };
    char lo[OUTCAP], hi[OUTCAP];
    int ln = 0, hn = 0;
    DWORD rc = 0;
    char detail[256];
    int i, ok;

    for (i = 0; i < (int)(sizeof(gates) / sizeof(gates[0])); i++) expect_wave(gates[i].name, gates[i].src, gates[i].expect);
    expect_wave_fail_mode("divzero", "tests/reg_divzero.wave", 0);
    expect_wave_fail_mode("intmindiv", "tests/reg_intmindiv.wave", 0);

    {
        char cmd[1024], eout[OUTCAP], eerr[OUTCAP];
        int en = 0, een = 0;
        DWORD erc = 1;
        snprintf(cmd, sizeof(cmd), "\"%s\" gates/print.wave --dynamic --elf -o out/reg_elf.elf", wave0);
        if (spawn_capture(cmd, eout, OUTCAP, &en, eerr, OUTCAP, &een, &erc) != 0 || erc != 0) {
            report(0, "elfdyn", "compile");
        } else {
            run_wsl("chmod +x out/reg_elf.elf; ./out/reg_elf.elf", eout, OUTCAP, &en, &erc);
            snprintf(detail, sizeof(detail), "rc=%lu got=%s", (unsigned long)erc, eout);
            report(erc == 0 && en == 23 && memcmp(eout, "[1, 2, 3]\n{x: 7, y: 8}\n", 23) == 0, "elfdyn", detail);
        }
    }

    if (compile_wave("gates/field_lo.wave", "out/field_lo.wave", 1) != 0 ||
        compile_wave("gates/field_hi.wave", "out/field_hi.wave", 1) != 0) {
        report(0, "field", "compile");
    } else {
        DWORD rc2 = 1;
        run_wave("out/field_lo.wave", lo, OUTCAP, &ln, &rc);
        run_wave("out/field_hi.wave", hi, OUTCAP, &hn, &rc2);
        ok = rc == 0 && rc2 == 0 &&
             !files_equal("out/field_lo.wave", "out/field_hi.wave", NULL) &&
             ln == 6 && hn == 6 &&
             memcmp(lo, "0\n1\n2\n", 6) == 0 && memcmp(hi, "0\n1\n2\n", 6) == 0;
        snprintf(detail, sizeof(detail), "bytes_differ=%d lo=%s hi=%s",
                 !files_equal("out/field_lo.wave", "out/field_hi.wave", NULL), lo, hi);
        report(ok, "field", detail);
    }

    if (compile_wave("gates/fate_on.wave", "out/fate_on.wave", 1) != 0 ||
        compile_wave("gates/fate_off.wave", "out/fate_off.wave", 1) != 0) {
        report(0, "fate", "compile");
    } else {
        run_wave("out/fate_on.wave", lo, OUTCAP, &ln, &rc);
        run_wave("out/fate_off.wave", hi, OUTCAP, &hn, &rc);
        ok = !files_equal("out/fate_on.wave", "out/fate_off.wave", NULL) &&
             ln == 5 && hn == 5 &&
             memcmp(lo, "same\n", 5) == 0 && memcmp(hi, "same\n", 5) == 0;
        snprintf(detail, sizeof(detail), "bytes_differ=%d on=%s off=%s",
                 !files_equal("out/fate_on.wave", "out/fate_off.wave", NULL), lo, hi);
        report(ok, "fate", detail);
    }

    if (compile_wave("gates/hello.wave", "out/hello_a.wave", 1) != 0 ||
        compile_wave("gates/hello.wave", "out/hello_b.wave", 1) != 0) {
        report(0, "det", "compile");
    } else {
        ok = files_equal("out/hello_a.wave", "out/hello_b.wave", NULL);
        report(ok, "det", NULL);
    }

    load_wave_hello();

    if (compile_wave("system/cli.wave", "out/cli.wave", 1) != 0) {
        report(0, "cli", "compile");
    } else {
        char got[OUTCAP];
        int n = 0;
        DWORD rc = 1;
        char detail[256];
        run_wsl("chmod +x wave; ./wave out/cli.wave echo hello", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "echo got=%s", got);
        report(n == 6 && memcmp(got, "hello\n", 6) == 0, "cli", detail);
        run_wsl("chmod +x wave; ./wave out/cli.wave uname", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "uname got=%s", got);
        report(n == 16 && memcmp(got, "Wave CLI x86_64\n", 16) == 0, "cliuname", detail);
        run_wsl("chmod +x wave; ./wave out/cli.wave help", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "help got=%s", got);
        report(n > 20 && strstr(got, "help ls cd pwd") != NULL, "clihelp", detail);
    }

    if (compile_wave("gates/hello.wave", "out/hello_cli.wave", 1) != 0 ||
        compile_wave("tests/cli_sys.wave", "out/cli_sys.wave", 1) != 0) {
        report(0, "clirun", "compile");
    } else {
        char got[OUTCAP];
        int n = 0;
        DWORD rc = 1;
        char detail[256];
        run_wave("out/cli_sys.wave", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "got=%s", got);
        report(strstr(got, "Hello from Wave!") != NULL && strstr(got, "0\n") != NULL, "clirun", detail);
    }

    if (compile_wave("val/val.wave", "out/val.wave", 1) != 0) {
        report(0, "val", "compile");
    } else {
        char got[OUTCAP];
        int n = 0;
        DWORD rc = 1;
        char detail[256];
        run_wsl("chmod +x wave; ./wave out/val.wave uname", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "uname got=%s", got);
        report(n == 19 && memcmp(got, "Val-OS Wave x86_64\n", 19) == 0, "val", detail);
        run_wsl("chmod +x wave; ./wave out/val.wave echo hello", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "echo got=%s", got);
        report(n == 6 && memcmp(got, "hello\n", 6) == 0, "valecho", detail);
        run_wsl("chmod +x wave; ./wave out/val.wave ls val", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "ls got=%s", got);
        report(strstr(got, "val.wave") != NULL && strstr(got, "shell.wave") != NULL, "valls", detail);
        run_wsl("chmod +x wave wave0; ./wave out/val.wave compile gates/hello.wave out/val_hello.wave && ./wave out/val.wave run out/val_hello.wave", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "run got=%s", got);
        report(strstr(got, "Hello from Wave!") != NULL && strstr(got, "0\n") != NULL, "valrun", detail);
    }

    if (compile_wave("tests/val_fs.wave", "out/val_fs.wave", 1) != 0) {
        report(0, "valfs", "compile");
    } else {
        char got[OUTCAP];
        int n = 0;
        DWORD rc = 1;
        char detail[256];
        run_wave("out/val_fs.wave", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "got=%s", got);
        report(n == 14 && memcmp(got, "hello.wave\nok\n", 14) == 0, "valfs", detail);
    }

    if (compile_wave("tests/val_boot.wave", "out/val_boot.wave", 1) != 0) {
        report(0, "valboot", "compile");
    } else {
        char got[OUTCAP];
        int n = 0;
        DWORD rc = 1;
        char detail[256];
        run_wsl("rm -f out/val_fate.mem out/val.vol out/val_store.mem; chmod +x wave; ./wave out/val_boot.wave", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "first got=%s", got);
        report(n == 2 && memcmp(got, "1\n", 2) == 0, "valboot", detail);
        run_wave("out/val_boot.wave", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "fast got=%s", got);
        report(n == 2 && memcmp(got, "2\n", 2) == 0, "valfast", detail);
    }

    if (compile_wave("tests/val_gpu.wave", "out/val_gpu.wave", 1) != 0) {
        report(0, "valgpu", "compile");
    } else {
        char got[OUTCAP];
        int n = 0;
        DWORD rc = 1;
        char detail[256];
        run_wave("out/val_gpu.wave", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "got=%s", got);
        report(n == 2 && memcmp(got, "1\n", 2) == 0, "valgpu", detail);
    }

    if (compile_wave("tests/val_adapt.wave", "out/val_adapt.wave", 1) != 0) {
        report(0, "valadapt", "compile");
    } else {
        char got[OUTCAP];
        int n = 0;
        DWORD rc = 1;
        char detail[256];
        run_wave("out/val_adapt.wave", got, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "got=%s", got);
        report(n == 8 && memcmp(got, "65\n80\n1\n", 8) == 0, "valadapt", detail);
    }
    return failed ? 1 : 0;
}

static int stage_static(void) {
    static const struct { const char *name; const char *src; const char *expect; } gates[] = {
        {"hello", "gates/hello.wave", "Hello from Wave!\n"},
        {"assign", "gates/assign.wave", "5\n"},
        {"prec", "gates/prec.wave", "10\n14\n"},
        {"when", "gates/when.wave", "small\nyes\n"},
        {"loop", "gates/loop.wave", "0\n1\n2\n"},
        {"fn", "gates/fn.wave", "30\n"},
        {"rule", "gates/rule.wave", "rule ok\n"},
        {"fact", "gates/fact.wave", "120\n"},
        {"peek", "gates/peek.wave", "65\n"},
        {"buf", "gates/buf.wave", "16\n"},
        {"outnum", "gates/outnum.wave", "42\n"},
        {"file", "gates/file.wave", "OK\n"},
        {"logic", "gates/logic.wave", "and\nor\nshort\nkeep\n"},
        {"emit", "gates/emit.wave", "Wave"},
        {"putch", "gates/putch.wave", "A\n"},
        {"nest", "gates/nest.wave", "110\n"},
        {"gpu", "tests/gpu_rule.wave", "0\n3\n765\n1\n32640\n1\n5625216\n1\n"},
        {"gbuf", "tests/gpu_buf.wave", "0\n3\n765\n32640\n5559680\n1\n"},
        {"gpuloop", "tests/gpu_loop.wave", "0\n3\n765\n32640\n1\n"},
        {"tile", "tests/tile_alloc.wave", "65\n4\nused\n0\n"},
        {"pipe", "tests/lang_static_pipe.wave", "202\n"},
        {"draw", "tests/lang_static_draw.wave", "77\n1\n"},
        {"gl", "tests/gl_rect.wave", "255\n0\n1\n1\n"},
        {"os", "tests/os_static.wave", "1\n15\n"},
        {"shadow", "tests/reg_shadow.wave", "11\n100\n15\n100\n105\n"},
        {"intmin", "tests/reg_intmin.wave", "-9223372036854775808\n"},
        {"topret", "tests/reg_topret.wave", "ok\n"},
    };
    char lo[OUTCAP], hi[OUTCAP];
    int ln = 0, hn = 0;
    DWORD rc = 0;
    char detail[256];
    int i, ok;
    unsigned char *bin = NULL;
    size_t n = 0;

    for (i = 0; i < (int)(sizeof(gates) / sizeof(gates[0])); i++)
        expect_wave_mode(gates[i].name, gates[i].src, gates[i].expect, 1);
    expect_wave_fail_mode("divzero", "tests/reg_divzero.wave", 1);
    expect_wave_fail_mode("intmindiv", "tests/reg_intmindiv.wave", 1);

    if (compile_wave_mode("gates/field_lo.wave", "out/s_field_lo.wave", 1) != 0 ||
        compile_wave_mode("gates/field_hi.wave", "out/s_field_hi.wave", 1) != 0) {
        report(0, "s_field", "compile");
    } else {
        run_wave("out/s_field_lo.wave", lo, OUTCAP, &ln, &rc);
        run_wave("out/s_field_hi.wave", hi, OUTCAP, &hn, &rc);
        ok = !files_equal("out/s_field_lo.wave", "out/s_field_hi.wave", NULL) &&
             ln == 6 && hn == 6 &&
             memcmp(lo, "0\n1\n2\n", 6) == 0 && memcmp(hi, "0\n1\n2\n", 6) == 0;
        snprintf(detail, sizeof(detail), "bytes_differ=%d lo=%s hi=%s",
                 !files_equal("out/s_field_lo.wave", "out/s_field_hi.wave", NULL), lo, hi);
        report(ok, "s_field", detail);
    }

    if (compile_wave_mode("gates/fate_on.wave", "out/s_fate_on.wave", 1) != 0 ||
        compile_wave_mode("gates/fate_off.wave", "out/s_fate_off.wave", 1) != 0) {
        report(0, "s_fate", "compile");
    } else {
        ok = files_equal("out/s_fate_on.wave", "out/s_fate_off.wave", NULL);
        snprintf(detail, sizeof(detail), "same_bytes=%d", ok);
        report(ok, "s_fate", detail);
    }

    if (compile_wave_mode("gates/hello.wave", "out/s_hello_a.wave", 1) != 0 ||
        compile_wave_mode("gates/hello.wave", "out/s_hello_b.wave", 1) != 0) {
        report(0, "s_det", "compile");
    } else {
        ok = files_equal("out/s_hello_a.wave", "out/s_hello_b.wave", NULL);
        report(ok, "s_det", NULL);
    }

    if (read_all("out/s_hello_a.wave", &bin, &n) != 0) {
        report(0, "s_wave", "read");
    } else {
        ok = n > 16 && memcmp(bin, "WAVE", 4) == 0 && bin[4] == 4;
        free(bin);
        report(ok, "s_wave", ok ? NULL : "header");
    }

    if (compile_wave_mode("gates/dtype.wave", "out/s_reject.wave", 1) == 0)
        report(0, "s_reject", "dtype compiled");
    else
        report(1, "s_reject", "dtype rejected");

    if (compile_wave_mode("gates/hello.wave", "out/s_hello_a.wave", 1) == 0 &&
        compile_wave_mode("gates/hello.wave", "out/d_hello.wave", 0) == 0) {
        ok = !files_equal("out/s_hello_a.wave", "out/d_hello.wave", NULL);
        report(ok, "split", ok ? "static!=dynamic" : "same bytes");
    } else {
        report(0, "split", "compile");
    }

    return failed ? 1 : 0;
}

static int boot(void) {
    static const struct { const char *name; const char *expect; } gates[] = {
        {"hello", "Hello from Wave!\n"},
        {"assign", "5\n"},
        {"prec", "10\n14\n"},
        {"when", "small\nyes\n"},
        {"loop", "0\n1\n2\n"},
        {"fn", "30\n"},
        {"rule", "rule ok\n"},
        {"fact", "120\n"},
        {"peek", "65\n"},
        {"buf", "16\n"},
        {"outnum", "42\n"},
        {"file", "OK\n"},
    };
    char out[OUTCAP], script[256], src[64], wave[64], detail[256];
    int n = 0, i;
    DWORD rc = 1;
    size_t bytes = 0;
    int ok;

    if (compile_wave("wavec.wave", "out/boot_c0.wave", 1) != 0) return 1;
    if (run_wsl("chmod +x wave; ./wave out/boot_c0.wave wavec.wave out/boot_b1.wave", out, OUTCAP, &n, &rc) != 0 || rc != 0) {
        fprintf(stderr, "C0 failed to build B1\n%s", out);
        return 1;
    }
    if (run_wsl("chmod +x wave; ./wave out/boot_b1.wave wavec.wave out/boot_b2.wave", out, OUTCAP, &n, &rc) != 0 || rc != 0) {
        fprintf(stderr, "B1 failed to build B2\n%s", out);
        return 1;
    }
    ok = files_equal("out/boot_b1.wave", "out/boot_b2.wave", &bytes);
    snprintf(detail, sizeof(detail), "bytes=%lu", (unsigned long)bytes);
    report(ok, "B1==B2", detail);

    for (i = 0; i < 12; i++) {
        snprintf(src, sizeof(src), "gates/%s.wave", gates[i].name);
        snprintf(wave, sizeof(wave), "out/%s_b1.wave", gates[i].name);
        snprintf(script, sizeof(script), "chmod +x wave; ./wave out/boot_b1.wave %s %s", src, wave);
        run_wsl(script, out, OUTCAP, &n, &rc);
        run_wave(wave, out, OUTCAP, &n, &rc);
        snprintf(detail, sizeof(detail), "rc=%lu got=%s", (unsigned long)rc, out);
        report(rc == 0 && n == (int)strlen(gates[i].expect) && memcmp(out, gates[i].expect, (size_t)n) == 0,
               gates[i].name, detail);
    }
    printf("%d failed\n", failed);
    return failed ? 1 : 0;
}

int main(int argc, char **argv) {
    char exe[MAX_PATH];
    char *slash;
    DWORD n = GetModuleFileNameA(NULL, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) die("cannot locate check.exe");
    slash = strrchr(exe, '\\');
    if (!slash) die("bad exe path");
    *slash = 0;
    strncpy(root, exe, MAX_PATH - 1);
    to_wsl(root, wsl_root);
    join(wave0, root, "wave0.exe");
    if (!SetCurrentDirectoryA(root)) die("cannot chdir to project root");
    CreateDirectoryA("out", NULL);

    if (argc >= 2 && strcmp(argv[1], "boot") == 0) return boot();
    if (argc >= 2 && strcmp(argv[1], "static") == 0) {
        stage_static();
        printf("%d failed\n", failed);
        return failed ? 1 : 0;
    }
    if (argc >= 2 && strcmp(argv[1], "gates") == 0) {
        stage0();
        printf("%d failed\n", failed);
        return failed ? 1 : 0;
    }
    if (argc >= 2) {
        fprintf(stderr, "usage: check.exe [gates|static|boot]\n");
        return 1;
    }
    stage0();
    stage_static();
    printf("%d failed\n", failed);
    return failed ? 1 : 0;
}
