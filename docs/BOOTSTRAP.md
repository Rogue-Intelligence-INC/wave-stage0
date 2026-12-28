# Wave 自举编译路线

`wavec.wave` 是用 Wave 写的编译器。C 的 Stage 0 编译器（`src/`）只做种子：编出第一份 `wavec`，之后编译器靠自己编译自己（不动点）。本文件定路线与每一步的门禁；语言规格见 [`SPEC.md`](../SPEC.md)，系统侧的纯 Wave 化见 Valhalla 仓的 `val-os/docs/PURE_WAVE.md`。

## 阶段

### Stage 0 — C 种子编译器（已落地，开始冻结）

- 产物：`wave0.exe`（宿主）、`wave0`（Linux）、装载器 `wave`（`src/load.c` + `src/lang_rt.c`）。
- 覆盖完整语言：动态/静态两版、浮点、字符串、数组/对象、GPU、Tile 四池、`bare.*` 原语、`--static --native-entry`。
- 2026-12-22 起，种子里按“数量不定长”原则改掉的固定表：全局名、每函数局部名、`on` 处理器表、函数表、调用修正表、字符串表、字符串池、返回/循环修正表、`use` 文件表，全部改为动态增长（旧的 128 全局上限已不存在，Val-OS 系统整体编译不再受此限制）。
- 仍为结构性常数的（属单表达式形状，不是程序规模）：每次调用参数 ≤8、每表达式项 ≤64。这些等 Stage 2 由 `wavec` 自己处理时再一并放开，种子不预先改 AST。

### Stage 1 — 整数子集自举（已落地，回归门禁中）

`wavec.wave` 覆盖：`fn`（参数遮蔽同名全局）、`buf`/`peek`/`poke`/`byte`、`when`/`? cond -> expr`/`loop`/`break`、整数输出、字符串字面量（进池回填，`out` 与字面量求值已通）、`syscall.*` 方法调用、全局/局部/参数表、调用与字符串修正、`WAVE v4` 头打包写出。

不动点门禁（`gates/check.c` 的 `check.exe boot`）：

```
wave0.exe wavec.wave -o out/boot_c0.wave        (B0 = 种子编的 wavec)
./wave out/boot_c0.wave wavec.wave out/boot_b1.wave   (B1 = B0 编的)
./wave out/boot_b1.wave wavec.wave out/boot_b2.wave   (B2 = B1 编的)
要求: B1 与 B2 字节完全相同
再用 B1 编译 12 个门禁程序并逐一运行比对输出:
hello assign prec when loop fn rule fact peek buf outnum file
```

历史记录（README）：53,524 字节，SHA256 `1ABF7629…5351`。2026-12-22 重跑（种子动态表结构 + Loader 拉起修复后）：57,121 字节，SHA256 `d3bb6f03…7c33`，B1==B2 仍成立。每改一次 `wavec.wave` 或种子，必须重跑这条链并更新记录；B1≠B2 时先查 `wavec.wave`，不就种子改行为迁就。

### Wave v0.1.0-alpha.1 全语法自举（2026-12-29，已落地）

继阶段 4（`ad5a072`，`0xE00000` 基址 + 位运算/`const`/`mem.*`/`io.*`，70,179 字节）之后，`wavec.wave` 已补齐 Wave v0.1.0-alpha.1 剩余全部 3 项语法：紧凑 `struct`（`Name.size` / `Name.field`、嵌套结构体与定长数组 `T[N]`、`buf` 常量表达式大小）、作用域 `fate { prefer(...); limit(...); observe(...); field(...); ... }` 与一等 `opgroup`（`Name.count` / `Name_select` / `Name`），并补齐 `;` 分隔与裸 `peek32/64` / `poke32/64`。同时移除了 384 KiB `tname` 缓冲（标识符直接引用 `src` 偏移），容量提升至 256 个函数、131,072 字节源码、32,768 个 token、131,072 字节代码与 2,048 个调用点。

- 不动点：`B1 == B2`，90,442 字节，SHA256 `833b365e0aab5e49e6762f2137d7a57686ca43b18b624f660f0faaff50cbc68e`。
- `B2` 编译并运行了 `reg_wave2_p1_const`、`reg_wave2_p2_struct`、`reg_wave2_p2_intrinsics`、`reg_wave2_p3_fate`、`reg_wave2_p3_opgroup` 及综合测试 `tests/reg_wave2_selfhost.wave`，输出与 `wave0` 完全一致。
- Val-OS 端内：Valhalla `val-os` 同步了同一份 `wavec.wave`，`ALGBENCH [31] fate_wavec_selfhost` 在系统内用 `/wavec.wave` 编译一段 302 字节的 Wave v0.1.0-alpha.1 源码（含 `struct`、`const`、`opgroup`、作用域 `fate { ... }`、原生位运算与 `io.out`）并运行，产出 1,410 字节，输出 `8 4 2 8 14 6 8 8`，结果 `PASS`；全量 5 组 QEMU 基准（含 `[32]`）全部 `PASS`，`EXCEPTIONS=0`，`LEFTOVER_PROCS=0`。

### Stage 2 — `wavec.wave` 覆盖完整语言（下一阶段）

按“一个特性一个门禁”推进；每加一个特性，先加一个只能用该特性写的门禁程序，再让 `wavec.wave` 通过它并保持 B1==B2：

| 顺序 | 特性 | 门禁思路 | 现在的缺口 |
|---|---|---|---|
| 1 | 浮点字面量与运算、负数格式化 | `gates/float.wave` 类程序输出比对 | `wavec` 词法只有整数路径 |
| 2 | 动态数组/对象、`len`、索引、方法调用 | `array`/`object`/`len` 门禁程序由 B1 编出并跑 | 种子侧已有，`wavec` 无 |
| 3 | `gpu.*` 算子与规则（`gpu.rule`、向量算子） | 向量点积门禁（结果对闭式期望） | `wavec` 无 gpu 分支 |
| 4 | `bare.*` 原语与 `--native-entry` | 编一个静态原生模块并被裸机/宿主调用 | `wavec` 无 bare 分支；Val-OS 的原生核心全靠这一项 |
| 5 | `db.*`、`draw.*`、`platform/compat/bridge`、`fate` 观测 | 对应种子门禁程序在 B1 下输出一致 | 仅 `fate on/off` 有部分处理 |
| 6 | 动态版语义（载荷+标签、字符串值、拆箱） | 同一门禁在动态模式与静态模式各一份 | `wavec` 只发静态整数代码 |

同时处理 `wavec.wave` 自己的固定缓冲：源码缓冲 64 KiB、token 表、`tname`、代码缓冲等都是写死大小（`src` 已接近写满）。改为经 Tile 池按需增长的表（思路同 Val-OS 卷容器增长），增长动作写出力触发扩容，不靠改大常数。

### Stage 3 — 种子冻结，Wave 编译器接管

- `src/` 只修装载器与种子级 bug；新语言特性只在 `wavec.wave` 落地，种子跟进仅限于保持不动点可达。
- Val-OS 的宿主构建改用 B2 编译系统源码：验收 = `build.ps1` 全过 + `check.ps1` 八阶段全绿（启动链、登录、文件、网络、桌面、浏览器、四核），外加原生模块（`mmu_core` 等 `--native-entry` 产物）字节或行为一致。
- 兼容性锚点：WAVE 文件头版本、静态机器调用约定、`bare.*` 语义三者不动；要动先升头版本并让装载器双版本可跑。

### Stage 4 — 裸机自编译不动点

- 卷上的编译器从“种子编的 wavec”换成 Stage 3 的 B2 产物。
- 在裸机里编译 `/gates/hello.wave`、`/gates/rule.wave`、`/gates/netid.wave` 并运行（现有 `compile` 命令路径），输出与宿主 B2 一致。
- 最终形态：裸机里能编 Val-OS 的 Wave 系统源码并启动新镜像的核心部分（`mkimg` 仍是宿主工具，不在系统内）。

## 规则

1. 不动点优先：任何改动以 B1==B2 为第一门禁，其次才是功能门禁。
2. 数量不设上限：表类结构一律动态增长；单次调用的参数个数这类单表达式形状常量单独列明，不与程序规模混为一谈。
3. 种子冻结后，语言演进走 `wavec.wave`；改种子必须同时证明不动点不破且记录 SHA 变化原因。
4. SHA 与字节数以每次重跑的实测为准写进 README 的自举节，历史值只作参照。
