# Wave

当前 A 测发布版本：**v0.1.0-alpha.2**（标准 SemVer，Alpha 测试版）。

Wave 是把组合规则转译为机器行为的语言。程序写意图与规则组合，编译器经 `lex/parse -> rewrite (9 个基础算子 + 框) -> derive (统一场选路 + x86-64 代码生成) -> emit` 直接产出二进制 **Wave 文件（v4）**（以及独立可运行的 `--elf`）。

当前仓库是可运行的 Wave Stage 0 实现：动态 Fate 版本、静态整数版本、GPU、Tile 四池内存、数据库、管道、图形、本机操作系统桥，以及用 Wave 写的命令行系统（`system/cli.wave`）。Val OS 是自己的系统，当前源码在 [Valhalla/val-os](https://github.com/Rogue-Intelligence-INC/Valhalla/tree/main/val-os)。本仓库仍保留 `val/` 作为语言侧对照与门禁。规格见 [`SPEC.md`](SPEC.md)，手册见 [`docs/handbook.md`](docs/handbook.md)。Wave v0.1.0-alpha.1 的语言扩展见 [`docs/WAVE_0_1_ALPHA_1_SPEC.md`](docs/WAVE_0_1_ALPHA_1_SPEC.md)。

原始参考实现仍在 `Wave`、`wave-c`、`wave-bin`、`wave-asm`。本仓库不改那些树。

## Wave v0.1.0-alpha.1

Wave v0.1.0-alpha.1 在 Stage 0 编译器上增加以下语言能力，分四个阶段落地（`ee62324`、`94ddc8d`、`8fb9e30`、`ad5a072`）。完整规格见 [`docs/WAVE_0_1_ALPHA_1_SPEC.md`](docs/WAVE_0_1_ALPHA_1_SPEC.md)。

- **原生位运算** `&`、`|`、`^`、`<<`、`>>`：动态、静态与 `--static --native-entry` 后端都生成真实的 x86-64 位运算指令。`>>` 是逻辑右移，移位次数按模 64 取值。优先级上 `<<` / `>>` 低于加减、高于比较，`&`、`^`、`|` 依次低于比较、高于 `&&`。
- **编译期 `const`**：`const NAME = expr`，常量表达式可使用整数、算术、位运算、比较、已定义的常量以及 `Name.size` / `Name.field` / `Name.count`；常量可用于任意表达式和 `buf` 大小。
- **紧凑布局 `struct`**：字段类型为 `u8`/`i8`/`byte`、`u16`/`i16`、`u32`/`i32`、`u64`/`i64`/`int`，也可为已定义的结构体或定长数组 `T[N]`。布局从偏移 0 顺序紧凑排列，不插入隐式填充；编译期生成 `Name.size`（总字节数）和 `Name.field`（字节偏移）。
- **统一 intrinsic 注册表**：`src/intrinsic.{h,c}` 集中登记 intrinsic 名称、参数个数、效应类别（`pure` / `mem` / `io` / `sys` / `device` / `serial`）与顺序（`none` / `acq_rel` / `barrier`）。规范别名 `mem.r8`/`mem.w8`/`mem.r32`/`mem.w32`/`mem.r64`/`mem.w64`（以及 `mem.peek*` / `mem.poke*`）、`io.out`、`io.byte` 降到既有操作，旧关键字保持可用。`wave0 --list-intrinsics` 打印注册表。
- **作用域 `fate { ... }`**：块首可写 `prefer(speed|quality|size|balanced)`、`limit(...)`、`observe(...)`、`field(i, e, r)`，降为 `OP_FRAME` 的 `FR_FATE` 帧；体内含设备、系统、IO 或串口效应时标记为 effect-pinned，表示 Fate 不得重排或丢弃这些效应。`fate on` / `fate off` 不变。
- **一等 `opgroup`**：`opgroup Name(params) { variant ... }` 生成 `Name.count`、`Name_select(idx, params...)` 和 `Name(params...)`；每个变体必须是已定义函数。
- **编译期符号防呆**：重复定义的块式 `fn`，以及函数与顶层全局变量、`buf`、`const`、`struct`、`opgroup` 等同名，都以 `file:line` 硬报错。多子句条件规则仍按顺序追加。

## Wave v0.1.0-alpha.2

Wave v0.1.0-alpha.2 包含两个本地提交：`e51023d`（无上限分块流式 GPU 传输与 CUDA 帧算子 12–16）和 `64b0789`（`wave0` 与 `wavec.wave` 的全局表去硬编码，以及 CUDA 纹理、字形、线框、UV 与显存合成算子）。

### 全局变量表去硬编码（`64b0789`）

- 此前 Stage 0 编译器把全局变量表固定在线性内存偏移 `0xD0000`–`0xD8000`（每项 16 字节，最多 2048 项），紧随其后的是 `WAVE_FATE_OFF` 运行时槽位；超出 2048 项时不会报编译错，而是静默覆盖运行时槽位。
- 现在 `src/derive.c`（动态后端）与 `src/derive_s.c`（静态后端）通过 `layout_globals` 把全局表紧接在模块静态数据（`buf` 与字符串池）之后、按 16 字节对齐放置，表长由模块实际全局变量数决定，Tile 堆紧随其后。不再有 2048 项上限。
- 编译期检查：全局表越过运行时堆单元，或任一内存区间（OS 桥、静态数据、全局表、Tile 堆、堆单元、Fate / Tile / 语言 / GPU 槽位、argv 页）越界或相互重叠时，直接报编译错。回归记录中，3001 个全局变量的模块以 `linear memory overflow: 3001 globals ... collide with the runtime heap cell` 退出（`rc=1`）。
- 自举编译器 `wavec.wave` 同步采用相同布局（`layout_globals`，全局引用先串成补丁链，布局确定后再回填地址），并去掉了原来 `ng >= 128` 的 128 项全局变量上限。
- 自举验证：`out/boot_b1.wave` 与 `out/boot_b2.wave` 字节完全相同，均为 **92,777 字节**，SHA256 `b87f3f16584c260ea483dbe1938cf3fdeef3ce931afc8e6f87675852368d7319`。

### 无上限分块流式 GPU 传输与 CUDA 帧算子（`e51023d`、`64b0789`）

- `src/gpu_ipc.h` 定义 `WAVEGPUS` 流信封（`GpuStreamHdr`）：一条消息由一个或多个 `chunk_idx` 连续的信封组成，最后一个带 `GPU_SF_LAST`；TCP 与 Virtio-Serial 使用同一格式。流传输没有元素数或字节数上限，缓冲区随 `total_bytes` 增长（`GPU_IPC_MAX_N` 只约束旧的文件邮箱）。
- 流控标志：`GPU_SF_QUIET`（执行但不回复）、`GPU_SF_PACED`（回复按 `aux` 字节分窗口释放，每个后续窗口等待一个 `GPU_SF_CREDIT` 信封）、`GPU_SF_WINDOW`（按窗口发送但不等待 credit）、`GPU_SF_AGAIN`（接收方扩容后重发上一回复）、`GPU_SF_RESET`。流内的旧 op 1–11 仍携带旧 `GpuJobHdr` 并以旧格式回复。
- `src/gpu_frame.cu` / `src/gpu_frame.c` / `src/gpu_frame.h` 实现帧算子，CUDA 代码由 `nvcc` 编译为 PTX 并内嵌为 `src/gpu_frame_ptx.h`，由 `wave_gpud.exe` 经 CUDA Driver API 在宿主 GPU 上执行：
  - op 12 `GPU_OP_SCENE_CACHE_PUT`：场景对象缓存；
  - op 13 `GPU_OP_VEC_TILE_RASTER`：矢量分块光栅化；
  - op 14 `GPU_OP_WAVE3D_TILE_RASTER`：Wave3D 分块光栅化；
  - op 15 `GPU_OP_UNIFIED_POST_AA`：统一后处理抗锯齿；
  - op 16 `GPU_OP_DIRTY_TILE_FETCH`：脏块回读。
- `64b0789` 补充：对象 kind 4（ARGB 纹理 `{w,h,px}`）与 kind 5（字形串）；像素命令中的文字节点（字形轮廓）与纹理节点；其他常驻显存表面的合成；3D 线框与 UV 纹理采样；显存常驻表面；显存内 mode 0 统一 Post-AA；脏块回读。空的缓存更新会在回复中宣告算子能力掩码与设备名（`GPU_CAP_PATH`、`GLYPH`、`TEX`、`MESH`、`WIRE`、`UV`、`AA`、`COMPOSE`，全集 `GPU_CAP_ALL = 0xFF`）。
- Fate 策略参数：分块边长可由 Fate 下发（0 表示默认），曲线展平容差、Post-AA 档位（1 保守、2 标准、3 更强）以及分辨率参数（头部 `H[22]` 阴影分辨率、`H[23]` 分辨率比例 /10000）都从请求头读取，不再固定在 kernel 内。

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
zig cc -std=c11 -O2 -o wave0.exe src/main.c src/lex.c src/parse.c src/rewrite.c src/derive.c src/derive_s.c src/gpu_emit.c src/fate_emit.c src/tile_emit.c src/lang_emit.c src/runtime.c src/emit.c src/intrinsic.c
zig cc -target x86_64-linux-musl -static -fPIE -pie -std=c11 -O2 -o wave src/load.c src/lang_rt.c src/gpu_drv.c
zig cc -target x86_64-linux-musl -static -fPIE -pie -std=c11 -O2 -o wave0 src/main.c src/lex.c src/parse.c src/rewrite.c src/derive.c src/derive_s.c src/gpu_emit.c src/fate_emit.c src/tile_emit.c src/lang_emit.c src/runtime.c src/emit.c src/intrinsic.c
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
| [`docs/WAVE_0_1_ALPHA_1_SPEC.md`](docs/WAVE_0_1_ALPHA_1_SPEC.md) | Wave v0.1.0-alpha.1：位运算、`const`、`struct`、intrinsic 注册表、作用域 `fate`、`opgroup`、符号防呆与自举覆盖 |
| [`docs/BOOTSTRAP.md`](docs/BOOTSTRAP.md) | 自举编译路线与各阶段门禁 |
| [`docs/MACHINE.md`](docs/MACHINE.md) | 用 Wave 生成机器映像、符号表与 ELF64 可重定位对象 |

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

Wave v0.1.0-alpha.1 阶段 4 与全语法自举升级把 `wavec.wave` 同步到 `0xE00000` 线性内存基址，完整覆盖 Wave v0.1.0-alpha.1 全部语法：原生位运算（`& | ^ << >>`）、`const`、紧凑 `struct`（`Name.size` / `Name.field`、嵌套结构体与定长数组 `T[N]`、`buf` 常量表达式大小）、`mem.*` / `io.*`（及裸 `peek32/64` / `poke32/64`）、作用域 `fate { prefer(...); limit(...); observe(...); field(...); ... }` 与一等 `opgroup`（`Name.count` / `Name_select` / `Name`）；同时去掉了 384 KiB `tname` 冗余缓冲，把容量扩到 256 个函数、131,072 字节源码、32,768 个 token、131,072 字节代码缓冲与 2,048 个调用点。

已验证 `out/boot_b1.wave` 与 `out/boot_b2.wave` 字节完全相同（2026-12-29，Wave v0.1.0-alpha.1 全语法自举）：
- 大小：**90,442 字节**
- SHA256：`833b365e0aab5e49e6762f2137d7a57686ca43b18b624f660f0faaff50cbc68e`
- `B2` 编译并运行了全部 Wave v0.1.0-alpha.1 回归测试（`reg_wave2_p1_const`、`reg_wave2_p2_struct`、`reg_wave2_p2_intrinsics`、`reg_wave2_p3_fate`、`reg_wave2_p3_opgroup` 以及综合测试 `tests/reg_wave2_selfhost.wave`），输出与 `wave0` 完全一致。

Val-OS 端内编译：Valhalla `val-os` 的 `ALGBENCH` 基准 `[31] fate_wavec_selfhost` 在 Val-OS 内把一段 Wave v0.1.0-alpha.1 源码（302 字节，使用 `struct`、`const`、`opgroup`、作用域 `fate { ... }`、原生位运算与 `io.out`）写入 VFS，调用卷上的 `/wavec.wave` 编译成 WAVE v4 文件（1,410 字节），再直接运行，程序输出 `8 4 2 8 14 6 8 8`，结束后删除临时文件。全量 `build.ps1` 与 5 组 QEMU 基准（`RENDBENCH`、`APPBENCH`、`IMEBENCH`、`MODBENCH`、`ALGBENCH [1]`–`[32]`）全部通过，`EXCEPTIONS=0`，`LEFTOVER_PROCS=0`。

## 当前范围与后续路线

- **已落地**：完整 Stage 0 语言与动态/静态编译器、独立 `--elf`、本机操作系统桥、`system/cli.wave`、Wave 写的 Val OS 命令行与 Fate 引导、VALVOL2 自有卷、QEMU 裸机 BIOS 引导、Wave 写的网络/USB/音频/附属磁盘驱动、底座常驻 GPU 会话，整数子集自举不动点 `B1 == B2`，以及 Wave v0.1.0-alpha.1（原生位运算、`const`、`struct`、统一 intrinsic 注册表、作用域 `fate { ... }`、`opgroup`、符号防呆），其中 `wavec.wave` 已完整自举 Wave v0.1.0-alpha.1 全部语法（含 `struct`、作用域 `fate { ... }` 与 `opgroup`）并在 Val-OS 内完成编译与运行。
- **已知限制 / 下一阶段**：
  - `wavec.wave` 当前覆盖整数子集，尚未覆盖浮点/字符串值/数组/对象等完整动态语言特性（Stage 2 目标）。
  - `--pe` / `--macho` 导出目前为实验性格式导出（生成代码仍为 Linux x86-64 syscall，尚未做跨平台 ABI/入口适配）。
  - 统一场参数 `e` / `r` 的独立代码路径选路与并行组合子 `A | B` 的语法与并行推导留待后续阶段。
  - GUI 桌面不在本阶段范围内。裸机镜像可在 QEMU 中从 BIOS 启动，并设置 VBE。
