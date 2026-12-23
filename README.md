# Wave

Wave 是把组合规则转译为机器行为的语言。程序写意图与规则组合，编译器经 `lex/parse -> rewrite (9 个基础算子 + 框) -> derive (统一场选路 + x86-64 代码生成) -> emit` 直接产出二进制 **Wave 文件（v4）**（以及独立可运行的 `--elf`）。

当前仓库是可运行的 Wave Stage 0 实现：动态 Fate 版本、静态整数版本、GPU、Tile 四池内存、数据库、管道、图形、本机操作系统桥，以及用 Wave 写的命令行系统（`system/cli.wave`）。Val OS 是自己的系统，当前源码在 [Valhalla/val-os](https://github.com/Rogue-Intelligence-INC/Valhalla/tree/main/val-os)。本仓库仍保留 `val/` 作为语言侧对照与门禁。规格见 [`SPEC.md`](SPEC.md)，手册见 [`docs/handbook.md`](docs/handbook.md)。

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
zig cc -target x86_64-linux-musl -static -fPIE -pie -std=c11 -O2 -o wave src/load.c src/lang_rt.c src/gpu_drv.c
zig cc -target x86_64-linux-musl -static -fPIE -pie -std=c11 -O2 -o wave0 src/main.c src/lex.c src/parse.c src/rewrite.c src/derive.c src/derive_s.c src/gpu_emit.c src/fate_emit.c src/tile_emit.c src/lang_emit.c src/runtime.c src/emit.c
zig cc -std=c11 -O2 -o wave_gpu.exe src/wave_gpu.c src/gpu_cuda.c
zig cc -std=c11 -O2 -o wave_gpud.exe src/wave_gpud.c src/gpu_cuda.c -lws2_32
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

静态 Wave 模块可通过 `--static --native-entry function` 指定一个供机器代码调用的函数入口。入口偏移写入 Wave 头，调用方按静态 Wave 调用约定从右到左压入 64 位参数并从 RAX 取回结果。调用方保存 RBX。此模式跳过程序启动初始化，线性内存和运行环境由嵌入方提供。它生成供嵌入的模块，字符串字面量需要普通装载模式。

静态机器入口还可使用 `bare.in8(port)`、`bare.in16(port)`、`bare.in32(port)`、`bare.out8(port, value)`、`bare.out16(port, value)`、`bare.out32(port, value)` 和 `bare.tsc()`。这些原语直接生成 x86-64 端口与计时指令，由调用方提供相应的处理器权限。

页表和中断初始化可使用 `bare.cr3()`、`bare.load_cr3(root)`、`bare.invlpg(address)`、`bare.load_idt(descriptor)`、`bare.rdmsr(register)` 和 `bare.wrmsr(register, value)`。静态机器入口中的 `bare.call(target, ...)` 可按 x86-64 SysV 约定调用由机器层提供的可信地址，最多传入四个参数。

### 用 Wave 生成机器入口

[机器映像接口](docs/MACHINE.md) 由 Wave 自身实现，直接生成 x86 引导、内核、符号表和 ELF64 可重定位对象。Val-OS 的 `bare/image.wave` 使用这套接口组织原有的静态原生模块。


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

GPU 加速对两个版本都有效，并且从启动开始作用于框架本身。底座发布驱动接口：探测、能力、计算提交、OpenGL 显示。程序启动时 GPU 默认打开。无依赖的 `buf` 循环、Fate 观测、帧缓冲清屏和 Val 引导里的向量运算都进入当前计算后端。`gpu.probe()` 选择 CUDA 或通用计算后端，`gl.init` 绑定软件 OpenGL。有依赖的循环仍走 CPU。`gpu.used()` 只在设备真正算完时为 1。

在 WSL 中运行：

```
./wave out/program.wave
./wave out/cli.wave
./wave out/val.wave
./out/program.elf
```

Val OS 的当前源码在 [Valhalla/val-os](https://github.com/Rogue-Intelligence-INC/Valhalla/tree/main/val-os)。宿主使用 VALVOL2 卷。裸机启动会枚举全部设备，网络、USB、提示音和附属磁盘由 Wave 驱动完成。本仓库的 `val/` 与那边保持同一套系统，供语言门禁使用。当前系统是命令行，登录和 shell 走串口。

裸机 Val 镜像：

```
qemu-system-x86_64 -drive file=out/valos.img,format=raw,if=ide -boot c -m 128 -vga std -serial stdio
```

裸机内核优先用 ATA 持久化同一份 VALVOL2 卷，没有 ATA 时改走 AHCI 或 NVMe。文件是 Fate 容器，放置和冷热介质由 Fate 调度，并经多轮优化改进。登录后可以 `run`、`compile`、`ping`、`usb`、`disk` 和 `audio`。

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

已验证 `out/boot_b1.wave` 与 `out/boot_b2.wave` 字节完全相同（2026-12-22，种子改为动态表结构、Loader 修复守护进程拉起等待后重跑）：
- 大小：**57,121 字节**
- SHA256：`d3bb6f037a0c6dc4a9c58fd72bf49ab229dc5814c94da8438d1a20d315ee7c33`
- 历史值（2026-12-20）：53,524 字节，`1ABF7629…5351`

## 当前范围与后续路线

- **已落地**：完整 Stage 0 语言与动态/静态编译器、独立 `--elf`、本机操作系统桥、`system/cli.wave`、Wave 写的 Val OS 命令行与 Fate 引导、VALVOL2 自有卷、QEMU 裸机 BIOS 引导、Wave 写的网络/USB/音频/附属磁盘驱动、底座常驻 GPU 会话，以及整数子集自举不动点 `B1 == B2`。
- **已知限制 / 下一阶段**：
  - `wavec.wave` 当前覆盖整数子集，尚未覆盖浮点/字符串值/数组/对象等完整动态语言特性（Stage 2 目标）。
  - `--pe` / `--macho` 导出目前为实验性格式导出（生成代码仍为 Linux x86-64 syscall，尚未做跨平台 ABI/入口适配）。
  - 统一场参数 `e` / `r` 的独立代码路径选路与并行组合子 `A | B` 的语法与并行推导留待后续阶段。
  - GUI 桌面不在本阶段范围内。裸机镜像可在 QEMU 中从 BIOS 启动，并设置 VBE。
