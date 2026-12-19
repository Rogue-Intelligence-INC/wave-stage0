# Wave

Wave 是把组合规则转译为机器行为的语言。程序写意图和规则组合，编译器把它们重写成规范算子，再推导成 x86-64。产物是 Wave 文件。

当前仓库是可运行的 Wave 实现：动态 Fate 版本、静态整数版本、GPU、Tile 内存、数据库、管道、图形、GUI、`keep`，以及 `platform` / `compat` / `bridge` 操作系统桥。规格见 [`SPEC.md`](SPEC.md)，手册见 [`docs/handbook.md`](docs/handbook.md)。

原始参考实现仍在 `Wave`、`wave-c`、`wave-bin`、`wave-asm`。本仓库不改那些树。

## 构建

本机用 Zig：

```
zig cc -std=c11 -O2 -o wave0.exe src/main.c src/lex.c src/parse.c src/rewrite.c src/derive.c src/derive_s.c src/gpu_emit.c src/fate_emit.c src/tile_emit.c src/lang_emit.c src/runtime.c src/emit.c
zig cc -target x86_64-linux-musl -static -fPIE -pie -std=c11 -O2 -o wave src/load.c src/lang_rt.c
zig cc -std=c11 -O2 -o wave_gpu.exe src/wave_gpu.c
zig cc -std=c11 -O2 -o wave_os.exe src/wave_os.c -luser32 -lgdi32
```

生成的 Wave 文件由 `wave` 在 WSL 中装载运行。当前环境的 Windows 盘挂载点是 `/mnt/host/c/...`。

## 用法

默认是动态版本。Fate 默认开启：运行时测量循环、按任务速度和 GPU 硬件选路，并在边际收益下降后 Collapse。

```
wave0.exe program.wave -o out/program.wave
wave0.exe program.wave --dynamic -o out/program.wave
wave0.exe program.wave --static -o out/program.wave
```

```wave
out "Hello from Wave!\n"

db users
users.put("a", 7)
out users.get("a")

data = 100
data -> transform -> output

draw.rect 0 0 8 8 255
draw.render
draw.save "out/hello.ppm"

out platform.probe()
compat.probe()
bridge.read()
```

Tile 是两个版本共用的内存管理器。动态版本的字符串、数组、对象也从 Tile 分配。

GPU 加速对两个版本都有效。程序里写 `gpu on`，装载器通过 `wave_gpu.exe` 把规则任务送到本机 GPU。

在 WSL 中运行：

```
./wave out/program.wave
```

## 文档

| 文件 | 内容 |
|---|---|
| [`SPEC.md`](SPEC.md) | 冻结语义与门禁 |
| [`docs/handbook.md`](docs/handbook.md) | 手册 |
| [`docs/SYNTAX.md`](docs/SYNTAX.md) | 语法 |
| [`docs/LANGUAGE_REFERENCE.md`](docs/LANGUAGE_REFERENCE.md) | 语言参考 |

## 门禁

```
zig cc -std=c11 -O2 -o check.exe gates/check.c
check.exe
check.exe gates
check.exe static
check.exe boot
```

## 自举

`wavec.wave` 是用 Wave 写的整数编译器。

```
wave0 wavec.wave -o out/boot_c0.wave
wave out/boot_c0.wave wavec.wave out/boot_b1.wave
wave out/boot_b1.wave wavec.wave out/boot_b2.wave
```

`out/boot_b1.wave` 与 `out/boot_b2.wave` 字节相同。

## 范围

语言层与本机操作系统桥已经落地。Val OS 与裸机 VBE 仍不在本仓库。
