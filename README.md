# Wave

Wave 是把组合规则转译为机器行为的语言。程序写意图与规则组合，编译器经 `lex/parse -> rewrite (9 个基础算子 + 框) -> derive (统一场选路 + x86-64 代码生成) -> emit` 直接产出二进制 **Wave 文件（v4）**（以及独立可运行的 `--elf`）。

当前仓库是可运行的 Wave Stage 0 实现：动态 Fate 版本、静态整数版本、GPU、Tile 四池内存、数据库、管道、图形、本机操作系统桥，以及用 Wave 写的命令行系统（`system/cli.wave`）与 Val OS（`val/`，含 Fate 引导、GPU 探测与适应循环）。规格见 [`SPEC.md`](SPEC.md)，手册见 [`docs/handbook.md`](docs/handbook.md)。

原始参考实现仍在 `Wave`、`wave-c`、`wave-bin`、`wave-asm`。本仓库不改那些树。

## 架构与核心特性

- **规则算子管线**：源码重写为 9 个基础算子（`lit` / `load` / `store` / `alu` / `cmp` / `ref` / `link` / `effect` / `leave`）与框组合子（`prog` / `bound` / `loop` / `decide`），再由 `derive` 推导为 x86-64 机器码。
- **统一场选路**：`i <= 0.7` 时局部变量全落栈、循环紧致；`i > 0.7` 时动态版前 2 个局部驻留 `(r12,r13)` / `(r14,r15)`、静态版前 4 个局部驻留 `r12`–`r15`，循环头 16 字节对齐。
- **动态 Fate 与静态整数双版本**：
  - `--dynamic`（默认）：动态类型（载荷 `rax` + 标签 `rdx`），运行时测量循环耗时与硬件状态并自动 Collapse。
  - `--static`：64 位整数、8 字节槽、关闭 Fate 钩子，拒绝浮点/动态容器。
- **运行时与内存语义**：
  - 函数参数始终遮蔽同名全局变量（含递归），非参数顶层全局变量在函数内仍可读写（见 `SPEC.md`）。
  - 动态字符串字面量在编译期去重打包，启动时一次性拷入线性内存静态池，循环内反复求值零堆分配。
  - Tile 为默认四池堆分配器；独立 `--elf` 在无 `./wave` 装载器时自动回退至线性内存 bump 分配器，动态数组/对象/字符串可直接原生运行。
  - 整数除/模在运行期检查除零与 `INT64_MIN / -1`，异常时以退出码 `1` 干净退出；负浮点（含 `(-1, 0)` 区间如 `-0.5`）与 `INT64_MIN` 正确格式化输出；顶层 `->` / `return` 干净结束程序。

## 构建

本机用 Zig：

```
zig cc -std=c11 -O2 -o wave0.exe src/main.c src/lex.c src/parse.c src/rewrite.c src/derive.c src/derive_s.c src/gpu_emit.c src/fate_emit.c src/tile_emit.c src/lang_emit.c src/runtime.c src/emit.c
zig cc -target x86_64-linux-musl -static -fPIE -pie -std=c11 -O2 -o wave src/load.c src/lang_rt.c
zig cc -target x86_64-linux-musl -static -fPIE -pie -std=c11 -O2 -o wave0 src/main.c src/lex.c src/parse.c src/rewrite.c src/derive.c src/derive_s.c src/gpu_emit.c src/fate_emit.c src/tile_emit.c src/lang_emit.c src/runtime.c src/emit.c
zig cc -std=c11 -O2 -o wave_gpu.exe src/wave_gpu.c
zig cc -std=c11 -O2 -o wave_os.exe src/wave_os.c -luser32 -lgdi32
```

生成的 Wave 文件由 `wave` 在 WSL 中装载运行。当前环境的 Windows 盘挂载点是 `/mnt/host/c/...`。

## 用法

```
wave0.exe program.wave -o out/program.wave
wave0.exe program.wave --dynamic -o out/program.wave
wave0.exe program.wave --static -o out/program.wave
wave0.exe program.wave --dynamic --elf -o out/program.elf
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

bare.full_init
out platform.probe()
compat.probe()
bridge.read()
fate.observe()
```

GPU 加速对两个版本都有效。程序里写 `gpu on`，装载器通过 `wave_gpu.exe` 把规则任务送到本机 GPU。

在 WSL 中运行：

```
./wave out/program.wave
./wave out/cli.wave
./wave out/val.wave
./out/program.elf
```

## 文档

| 文件 | 内容 |
|---|---|
| [`SPEC.md`](SPEC.md) | 冻结语义、算子重写与门禁规格 |
| [`docs/handbook.md`](docs/handbook.md) | 完整手册（含 Val OS、CLI 与自举说明） |
| [`docs/SYNTAX.md`](docs/SYNTAX.md) | 语法速查 |
| [`docs/LANGUAGE_REFERENCE.md`](docs/LANGUAGE_REFERENCE.md) | 运行时接口、类型与线性内存布局 |

## 门禁与验证状态

```
zig cc -std=c11 -O2 -o check.exe gates/check.c
check.exe
check.exe gates
check.exe static
check.exe boot
```

- 所有门禁均校验真实程序 stdout **及退出码（`rc == 0`；错误保护用例校验 `rc == 1`）**。
- `check.exe`（动态 + 静态 + CLI + Val OS + 7 项回归用例 `tests/reg_*.wave` + 独立 ELF 动态门禁 `elfdyn`）：**0 failed**。
- `check.exe boot`（自举不动点 `B1 == B2` + 11 项自举门禁）：**0 failed**。

## 自举

`wavec.wave` 是用 Wave 写的整数子集自举编译器（已支持函数参数遮蔽同名全局变量）。

```
wave0.exe wavec.wave -o out/boot_c0.wave
./wave out/boot_c0.wave wavec.wave out/boot_b1.wave
./wave out/boot_b1.wave wavec.wave out/boot_b2.wave
```

已验证 `out/boot_b1.wave` 与 `out/boot_b2.wave` 字节完全相同：
- 大小：**53,524 字节**
- SHA256：`1ABF762921E9F70A48FD169782F181C98ACD56A726275E88F348F1578B251535`

## 当前范围与后续路线

- **已落地**：完整 Stage 0 语言与动态/静态编译器、独立 `--elf`、本机操作系统桥、`system/cli.wave`、Wave 写的 Val OS 命令行与 Fate 引导，以及整数子集自举不动点 `B1 == B2`。
- **已知限制 / 下一阶段**：
  - `wavec.wave` 当前覆盖整数子集，尚未覆盖浮点/字符串值/数组/对象等完整动态语言特性（Stage 2 目标）。
  - `--pe` / `--macho` 导出目前为实验性格式导出（生成代码仍为 Linux x86-64 syscall，尚未做跨平台 ABI/入口适配）。
  - 统一场参数 `e` / `r` 的独立代码路径选路与并行组合子 `A | B` 的语法与并行推导留待后续阶段。
  - GUI 与裸机 VBE 不在本阶段范围内。
