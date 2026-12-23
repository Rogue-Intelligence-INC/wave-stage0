# Wave 规则算子与 Stage 0 架构规格

冻结日期：2026-12-20  
范围：Wave 语言、操作系统桥，以及用 Wave 写的 Val OS。不改原来的 `Wave`、`wave-c`、`wave-bin`、`wave-asm`、`wave-rebuild`、Val OS 仓库。

本文件是 Stage 0 的唯一语义与门禁依据。实现必须能被本文件判定对错。

---

## 1. 架构

```
Wave 源码
  → lexer / parser     冻结语法 → AST
  → rule_rewrite       AST → 规范算子树（抽象机器）
  → derive             算子树 + (i,e,r) → x86-64
  → emit               Wave 文件
```

同一套管线有两个推导版本：

- `--dynamic`：Fate 架构。值为动态类型，载荷在 `rax`，标签在 `rdx`。这是默认版本。Fate 默认开启：运行时观测循环耗时与 GPU 使用，按任务速度和硬件状态选择等价路径，并在边际收益下降后 Collapse。
- `--static`：静态整数版本。值为 64 位整数，槽宽 8 字节。字符串只作为 `out` / `emit` / `syscall.open` 的原始字面量。浮点、字符串值、数组、对象、`len` 编译失败。Fate 关闭，不插入测量钩子，不改机器码。

两个版本都输出 Wave 文件，共用 lexer / parser / rewrite / loader。

规则是状态变换算子，不是位掩码标签。  
`(i,e,r)` 只选择等价推导路径，不改变“做的是加法还是减法”。  
动态版本把 `(i,e,r)` 交给 Fate 在运行时继续适应。静态版本的场参数在编译后固定。

抽象机器状态：名字绑定、1 MiB 线性内存、当前值、框栈。  
寄存器分配只属于 `derive_x86_64`。

同一源码只能得到一棵规范树。`(i,e,r)` 不参与重写。  
每一种 Stage 0 行为都必须落到第 3.3 节的某一条重写。没有对应条目的行为不得静默忽略。

---

## 2. 冻结语法

- 换行结束语句。空格与 Tab 分隔记号。`#` 起到行尾是注释。
- 语句开头的 `->` 与 `return` 都表示返回。
- 语句中的 `a -> b -> c` 是管道：把左侧值依次交给右侧函数。
- `break` 离开最内层 `loop`。
- 假分支关键字是 `otherwise`。
- 调用必须带括号：`add(10, 20)`。方法调用写作 `users.put("a", 1)`。
- `draw` / `window` / `component` / `button` 也接受空格参数：`draw.rect 0 0 8 8 255`。
- 函数：`fn name p1 p2 { ... }`，也接受 `fn name(p1, p2) { ... }`。
- 条件规则是同一函数的简写，不另设执行机制。`fn abs(x) ? x >= 0 -> x` 降为参数绑定、条件判断和返回。同名规则必须连续出现，参数名一致，按源码顺序判断。先成立的条件返回其结果，后面的条件和结果不再求值。全部不成立且没有默认结果时返回 `0`。`fn abs(x) -> x` 是默认结果，必须写在该函数最后一条。函数体内的 `? cond -> expr` 等于 `when cond { -> expr }`。
- 旧写法 `fn name params { ... }` 与 `when` / `otherwise` 继续有效。
- 作用域：顶层名字是全局变量，函数可以读写。函数参数和函数内新赋值的名字是局部变量，并遮蔽同名全局变量。
- 动态版本的值是动态类型。运行时类型为整数、浮点、字符串、数组、对象。变量可以改类型。
- 静态版本的值是 64 位整数。`name[i]` 按字节访问。
- 整数仍是 64 位有符号。两个整数的 `/` 仍是向零取整的整数除法。
- 浮点是 IEEE 754 binary64。字面量带小数点，例如 `3.14`。
- 字符串是一等值。`"hello"` 是字符串。`+` 连接两个字符串。字符串比较按无符号字节字典序。
- 数组字面量：`[1, 2, 3]`。下标从 0 开始。`a[i] = v` 在 `i == len` 时追加。
- 对象字面量：`{x: 10, y: 20}`。字段用 `o.x` 或 `o["x"]` 读写。
- `buf` 名字绑定到线性内存偏移，类型为整数。对整数值做 `name[index]` 仍按字节访问，与 `buf` 相同。
- 单独的 `out "..."` 按原样写出。`out` 后面若是其他表达式，按类型打印并追加换行。

### 2.1 语句

```
x = expr
a[i] = expr
a[i][j] = expr
o.x = expr
rows[0].score = expr
out "text"
out expr
emit expr
byte(expr)
putchar(expr)
buf name size
poke(addr, val)
peek(addr)
peek32(addr)
poke32(addr, val)
when cond { ... }
when cond { ... } otherwise { ... }
loop { ... }
break
-> expr
return expr
fn name params { ... }
fn name(params) { ... }
fn name params ? cond -> expr
fn name -> expr
? cond -> expr
name(args)
unified { i: v  e: v  r: v }
fate on
fate off
limit N
fate.on()
fate.path()
fate.collapsed()
fate.gain()
fate.i()
fate.e()
fate.r()
fate.limit()
fate.limit(n)
fate.field(i, e, r)
fate.ticks()
tile.alloc(size)
tile.free(addr, size)
tile.compact()
tile.ratio()
tile.used()
tile.size()
tile.pools()
syscall.exit(n)
syscall.write(fd, addr, len)
syscall.read(fd, addr, len)
syscall.open(path, flags, mode)
syscall.close(fd)
syscall.mkdir(path, mode)
syscall.rmdir(path)
syscall.unlink(path)
syscall.chdir(path)
syscall.getcwd(addr, len)
syscall.rename(old, new)
syscall.getdents(fd, addr, len)
syscall.stat(path, addr)
syscall.getpid()
syscall.fork()
syscall.wait(pid)
syscall.exec(path)
syscall.exec2(path, arg)
syscall.exec4(path, a, b, c)
syscall.lseek(fd, off, whence)
syscall.gc()
syscall.setuser(uid)
syscall.preserve(path, on)
syscall.net(op, arg)
syscall.audio(op)
syscall.usb(op, arg)
syscall.disk(op, lba)
syscall.hw(op, a, b)
fs.list(path)
fs.cwd()
fs.read(path)
fs.write(path, text)
fs.mkdir(path)
fs.remove(path)
fs.chdir(path)
fs.copy(src, dst)
sys.run(path)
sys.compile(src, dst)
sys.pid()
argc()
arglen(i)
argbyte(i, j)
getchar()
len(expr)
gpu on
gpu off
gpu.rule orbital entropy op add size 256
gpu.fill(buf, n, start, step)
gpu.add(a, b, c, n)
gpu.mul(a, b, c, n)
gpu.sub(a, b, c, n)
gpu.sum(a, n)
gpu.dot(a, b, n)
gpu.last()
gpu.used()
gpu.probe()
gpu.ready()
gpu.backend()
gpu.vendor()
gpu.device()
gpu.vram()
gpu.display()
gpu.gl()
gl.init
gl.clear
gl.rect
gl.present
gpu.c0()
gpu.c1()
gpu.clast()
peek32(addr)
poke32(addr, val)
peek64(addr)
poke64(addr, val)
use rules/db
db users
db cache hint="cache"
users.put("key", value)
users.get("key")
users.del("key")
users.count
db.all
data -> transform -> output
draw.rect 0 0 8 8 255
draw.circle 16 16 3 128
draw.line 0 20 10 20 64
draw.text 2 2 "OK" 255
draw.render
draw.save "out.ppm"
draw.get(0, 0)
window.create("t", 32, 32)
window.show
component.button("btn1", 2, 2, 12, 8, "OK")
component.input("in1", 2, 14, 16, 8)
gui.render_all
on.click btn { ... }
event.post("btn")
keep
keep.stop()
platform.probe
compat.probe
bridge.read
bridge.ticks
bridge.pixel x y color
bridge.wait_frame
bare.full_init
fate.observe
```

赋值目标可以是名字、下标或字段，并且可以嵌套。  
`syscall.open` 的 path 可以是字符串字面量，也可以是字符串值，或指向以 0 结尾路径的线性内存偏移。  
`argc` / `arglen` / `argbyte` 读取进程参数。`argbyte` 返回指定参数的第 `j` 个字节。  
`getchar()` 从标准输入读一个字节；读到末尾返回 `-1`。  
`putchar(n)` 与 `byte(n)` 都写出一个字节。

`buf name size` 在线性内存中划出 `size` 字节，名字绑定到该区域起点偏移。  
线性内存 `0x0000`–`0x3FFF` 留给操作系统桥。`buf` 从 `0x4000` 起分配。  
`name[index]` 按字节访问该区域。  
`peek` / `poke` 的地址是线性内存偏移。`peek` 读 1 字节，`peek32` 读 32 位小端，`peek64` 读 64 位。  
读写 `0x0000`–`0x3FFF` 时，装载器先刷新桥接协议。
`syscall.read/write` 的 `addr` 也是线性内存偏移。

### 2.2 表达式优先级

从高到低：

1. 原子：整数、浮点、字符串、数组字面量、对象字面量、名字、`peek(addr)`、`name(args)`、`len(expr)`、`getchar()`、`(expr)`
2. 后缀：`expr[index]`、`expr.field`、`expr.length`、`expr.method(args)`
3. `*` `/` `%`
4. `+` `-`
5. `==` `!=` `<` `>` `<=` `>=`
6. `&&`
7. `||`

整数：十进制，或 `0x` 十六进制。  
比较结果为整数 `0` 或 `1`。  
`&&` 与 `||` 短路，结果为整数 `0` 或 `1`。

### 2.5 动态运算

- 整数与整数：算术、比较与原来相同。
- 任一端是浮点、另一端是整数或浮点：先提升为浮点再运算。`/` 得到浮点。
- 字符串 `+` 字符串：连接。
- 两个字符串的 `==` `!=` `<` `>` `<=` `>=` 按无符号字节字典序。较短的前缀更小。
- 不同类型做 `==` 为假，`!=` 为真；其余比较失败并退出。
- 字符串下标得到该字节的整数。数组下标得到元素。对象下标或字段得到值。
- `len(x)` 与 `x.length`：字符串返回字节数，数组返回元素数，对象返回字段数。
- 对象字段若名为 `length`，用 `o["length"]` 读取。
- `when` 的条件，以及 `&&` / `||` 的运算数：整数 `0`、浮点 `0`、空字符串、空数组、空对象为假，其余为真。
- `out "..."` 仍按原样写出，不自动加换行。
- `out expr` 按类型打印并追加换行。数组打印为 `[e1, e2]`，对象打印为 `{k: v}`，字符串在容器内按原文写出。
- `emit expr` 要求字符串，按字节写出，不加换行。
- `peek` / `poke` / `byte` / `putchar` / `syscall` 的数值参数取整数值。

### 2.3 统一场

规范名：`i` `e` `r`。  
含义：信息密度、熵梯度、关系强度。  
默认：`0.5 / 0.5 / 0.5`。  
范围：解析后夹紧到 `[0, 1]`。  
若写出的数 `> 1` 且 `<= 1000`，按千分之一解释（`800` → `0.8`）。

### 2.4 仍拒绝的名字

遇到下列名字作为语句开头时：报错，不静默跳过。

`blackhole`、`MeshBrain`、`MultiNova`、`BaseForce`、`TileQuattro`。

本仓库用 Wave 实现 Val OS 命令行系统。启动走 Fate 引导：读 Fate 记忆，探测平台、桥接、Tile 与 GPU，再进入内核。命令模式静默引导。本机通过装载器注入桥接协议。裸机镜像 `out/valos.img` 由 BIOS 从 16 位进入 32 位和 64 位，设置 VBE，再把同一份 Wave Val 交给内核。

Val 使用自己的卷格式 **VALVOL2**，不是 Linux 文件系统。宿主上的卷文件是 `out/val.vol`。裸机内核优先用 ATA 读写镜像后部的同一格式；没有 ATA 时改走 AHCI 或 NVMe。超级块魔数 `VALVOL02`，版本 2，128 个容器，每个 256 字节，数据放在 extent 堆里。容器记录路径、类型、权限、所有者、大小、池、介质、重要性和访问计数。文件是 Fate 容器：放置按访问密度、变动和关系调度，再经多轮优化改进。热容器把真实字节缓存在 Tile 池。删除先标记待清理，`gc` 再回收；`preserve` 保护容器；权限按所有者和 uid 检查。Fate 记忆写成 `VALEXP01` 体验文件。`cat` 对 Wave 文件、体验文件和卷只报告类型，不倾倒原始二进制。卷上的字节在打开时再装入。

宿主 Val 通过 `val/vol.wave` 读写 `out/val.vol`。裸机 `run` 在内核里装入另一个 Wave 文件，子程序退出后回到原来的 shell；`compile` 运行卷上的 `/wavec.wave`。登录用户为 `val`、`root`、`guest`。内核枚举全部 PCI 功能与平台设备，按公开的 AHCI、NVMe、xHCI、e1000、virtio、VBE、PS/2 接口绑定通用驱动。未知设备保留在清单里，Fate 再按类回退并记录结果，启动继续。启动盘 VALVOL2 在 Wave 运行前由内核读写。Wave 起来之后，`val/hw.wave` 通过 `syscall.hw` 访问 PCI、MMIO、端口和物理内存；`val/net.wave`、`val/usb.wave`、`val/audio.wave`、`val/disk.wave` 用命名状态函数完成以太网、USB、提示音和附属磁盘扇区。`syscall.net`、`syscall.audio`、`syscall.usb` 在裸机上不再提供这些服务。看见 NVIDIA 设备时映射其寄存器；虚拟机里没有可提交的 CUDA 设备时，计算仍走通用后端。桥接时间戳以毫秒计，频率为 1000。Val 入口是 `val/val.wave`。当前系统是命令行，登录和 shell 走串口。GUI 桌面仍后置。

---

## 3. 基础算子与组合子

### 3.1 九个基础算子

| 算子 | 作用 |
|---|---|
| `lit` | 放入立即值 |
| `load` | 按位置取值 |
| `store` | 按位置写值 |
| `alu` | 算术，靠 `op` 区分 |
| `cmp` | 比较，产生 0/1 |
| `ref` | 形成地址或下标位置 |
| `link` | 调用路径与传参 |
| `effect` | syscall / 输出 |
| `leave` | `break` 或返回，离开当前框 |

实现上的辅助算子都由这九个算子组合出来，不另开语义：

| 辅助 | 含义 |
|---|---|
| `load8` / `store8` | 线性内存字节读写 |
| `index` / `index_set` | 动态下标或字段读写 |
| `makearr` / `makeobj` | 构造数组或对象 |
| `len` | 取长度 |
| `logic` | 短路 `&&` / `||` |
| `param` | 读取调用参数 |

### 3.2 三个组合子

| 组合子 | 作用 |
|---|---|
| `A ; B` | 先 A 后 B |
| `frame[slots...]` | 在框内执行。框类：`prog` `bound` `loop` `decide` |
| `A \| B` | 无依赖并列。Stage 0 推导时串行化为 `A ; B` |

`call` = `link ; bound_call`  
`ret` = `leave ; bound_exit`  
顺序本身是语义。

### 3.3 规范重写

同一源码只能得到一棵规范树。`(i,e,r)` 不参与重写。

#### 绑定与赋值

```
x = e
  ⇒ store (ref var x) e'

a[i] = v
  ⇒ index_set a' i' v'

a[i][j] = v
  ⇒ index_set (index a' i') j' v'

o.x = v
  ⇒ index_set o' (lit str "x") v'

rows[0].score = v
  ⇒ index_set (index rows' (lit 0)) (lit str "score") v'

buf d 16
  ⇒ store (ref var d) (ref bind d 16)
```

#### 取值

```
x
  ⇒ load (ref var x)

n
  ⇒ lit int n

3.14
  ⇒ lit float 3.14

"hi"
  ⇒ lit str "hi"

[a, b]
  ⇒ makearr [a', b']

{x: a}
  ⇒ makeobj [("x", a')]

a[i]
  ⇒ index a' i'

o.x
  ⇒ index o' (lit str "x")

users.put(k, v)
  ⇒ effect lang.mcall put [users', k', v']

draw.get(x, y)
  ⇒ effect draw.get [x', y']

o["x"]
  ⇒ index o' (lit str "x")

d[i]          # d 为 buf 或整数值
  ⇒ index d' i'     # 运行时按字节读

peek(a)
  ⇒ load8 (ref mem a')

len(x)
  ⇒ len x'

x.length
  ⇒ len x'
```

#### 运算

```
a + b
  ⇒ alu add a' b'

a - b
  ⇒ alu sub a' b'

a * b
  ⇒ alu mul a' b'

a / b
  ⇒ alu div a' b'

a % b
  ⇒ alu mod a' b'

-a
  ⇒ alu sub (lit 0) a'

a == b
  ⇒ cmp eq a' b'

a != b
  ⇒ cmp ne a' b'

a < b
  ⇒ cmp lt a' b'

a > b
  ⇒ cmp gt a' b'

a <= b
  ⇒ cmp le a' b'

a >= b
  ⇒ cmp ge a' b'

a && b
  ⇒ logic and a' b'     # 左为假则不求右

a || b
  ⇒ logic or a' b'      # 左为真则不求右
```

#### 控制

```
when c { T }
  ⇒ decide[ c', T', empty ]

when c { T } otherwise { E }
  ⇒ decide[ c', T', E' ]

loop { B }
  ⇒ loop[ B' ]

break
  ⇒ leave loop

-> e
  ⇒ leave bound e'

return e
  ⇒ leave bound e'

fn f p { B }
  ⇒ bound f [ store p_slot (param 0) ; B' ; leave bound (lit 0) ]

f(1)
  ⇒ link f [ lit 1 ]
```

#### 效果

```
out "text"
  ⇒ effect outstr "text"          # 原样写出

out e
  ⇒ effect out e'                 # 按类型打印并换行

emit e
  ⇒ effect emit e'                # 字符串字节，不换行

byte(e)
  ⇒ effect byte e'

putchar(e)
  ⇒ link putchar [e']

poke(a, v)
  ⇒ store8 (ref mem a') v'

syscall.exit(n)
  ⇒ effect exit [n']

syscall.write(fd, addr, len)
  ⇒ effect write [fd', addr', len']

syscall.read(fd, addr, len)
  ⇒ effect read [fd', addr', len']

syscall.open(path, flags, mode)
  ⇒ effect open [path', flags', mode']

syscall.close(fd)
  ⇒ effect close [fd']

syscall.mkdir(path, mode)
  ⇒ effect mkdir [path', mode']

syscall.rename(old, new)
  ⇒ effect rename [old', new']

peek32(a)
  ⇒ load32 (ref mem a')

poke32(a, v)
  ⇒ store32 (ref mem a') v'

fs.list(path)
  ⇒ effect fs.list [path']

sys.run(path)
  ⇒ effect sys.run [path']

syscall.fork()
  ⇒ effect fork []

syscall.wait(pid)
  ⇒ effect wait [pid']

syscall.exec2(path, arg)
  ⇒ effect exec2 [path', arg']

argc()
  ⇒ link argc []

arglen(i)
  ⇒ link arglen [i']

argbyte(i, j)
  ⇒ link argbyte [i', j']

getchar()
  ⇒ link getchar []
```

#### 场与 Fate

```
unified { i: v  e: v  r: v }
  ⇒ 空序列，只更新后续推导用的场

fate on
  ⇒ 动态版本打开运行时 Fate；静态版本为空操作

fate off
  ⇒ 动态版本关闭运行时 Fate；静态版本为空操作

limit N
  ⇒ 动态版本写入资源上限百分比；静态版本为空操作

fate.on() / fate.path() / fate.collapsed() / fate.gain() / fate.i() / fate.ticks()
  ⇒ 读取 Fate 状态

fate.observe() / fate.has_display() / fate.has_input() / fate.pixels() / fate.quality() / fate.batch()
  ⇒ Fate 读取桥接协议：显示就绪、输入就绪、像素数、画质与批大小

fate.e() / fate.r() / fate.limit() / fate.limit(n) / fate.field(i, e, r)
  ⇒ 读取或写回 Fate 场、资源上限，并同步 Tile 选池
```

动态版本默认 `fate on`。每个循环插入测量。无嵌套循环的循环再生成两条等价路径：紧凑路径与 16 字节对齐路径。Fate 先交替测量，再按更短耗时选路；GPU 已使用或 `i > 0.7` 时偏向对齐路径。任务侧用循环耗时更新收益，硬件侧用 GPU 使用更新场。收益增量小于 `0.05`，或使用率超过 `limit`，则 Collapse：固化当前路径并关闭 Fate。

Fate 状态放在线性内存 `0xD8000`。全局变量在 `0xD0000`，语言运行时状态在 `0xDA000`，GPU 状态在 `0xE0000`。  
操作系统桥占用 `0x0000`–`0x3FFF`。  
静态版本不插入这些钩子。`fate on` 与 `fate off` 的机器码相同。

#### Tile

Tile 是内存管理器。堆区从 `buf` 之后开始，到 `0xCF000` 结束，再分成 TileQuattro 四池：`BlackHole`、`MeshBrain`、`MultiNova`、`BaseForce`。  
`i > 0.8` 选 BlackHole，`r > 0.8` 选 MeshBrain，`e > 0.5` 选 BaseForce，否则选 MultiNova。池满时改试其余池。  
动态版本的字符串、数组、对象也从 Tile 分配。Fate 观测 `tile.ratio()`，使用率超过 `0.8` 时做适应。  
Tile 状态放在线性内存 `0xD9000`。

```
tile.alloc(size)
  ⇒ 返回线性内存偏移

tile.free(addr, size)
  ⇒ 归还该池的用量；若是池尾分配则回退 bump

tile.compact()
  ⇒ 刷新用量与使用率

tile.ratio() / tile.used() / tile.size() / tile.pools()
  ⇒ 使用率千分比、已用字节、总字节、池数
```

#### 拒绝

```
use path
  ⇒ 编译期并入目标 Wave 源码

db users
  ⇒ store users (effect db.create ["users"])

data -> transform -> output
  ⇒ data = output(transform(data))

draw.rect / draw.circle / draw.line / draw.text / draw.render / draw.save / draw.get
window.create / component.button / gui.render_all
keep
  ⇒ 对应语言效果。绘图读写桥接帧缓冲。`keep` 与 `event.poll` 消费桥接输入队列。无窗口助手时 keep 在空事件队列后返回。窗口助手运行时 keep 维持到关闭、Esc 或 keep.stop。

platform.probe / compat.probe / bridge.read / bare.full_init
  ⇒ 操作系统效果。装载器填写桥接协议。显示未就绪时 `bridge.read` 返回 `0`。

blackhole / MeshBrain / MultiNova / BaseForce / TileQuattro
  ⇒ 编译失败
```

#### 操作系统桥

装载器在程序启动前填写桥接协议。字段是 32 位小端。

| 偏移 | 含义 |
|---|---|
| `0x1000` | 帧缓冲偏移 |
| `0x1004` | 宽 |
| `0x1008` | 高 |
| `0x100C` | 行字节数 |
| `0x1010` | 像素格式，`0` 为 RGBA |
| `0x1014` | 显示就绪 |
| `0x2000` | 输入队列偏移，固定为 `0x2100` |
| `0x2004` | 队列头 |
| `0x2008` | 队列尾 |
| `0x200C` | 输入就绪 |
| `0x3000` | 时间戳 |
| `0x3004` | 频率 |

```
platform.probe
  ⇒ 用非破坏性 getpid 探测。Linux 为 1，syscall 基数 0。macOS 为 2，基数 0x2000000。否则为 3。

compat.probe
  ⇒ 设备位：显示 1，输入 2，时间 4，存储 8，网络 16，音频 32。本机托管环境报告已探测到的位。

bridge.read
  ⇒ 显示未就绪返回 0。就绪后同步帧缓冲并返回设备位。

bridge.ticks / bridge.freq / bridge.width / bridge.height / bridge.ready
bridge.pixel(x, y, color)
bridge.has_input / bridge.read_input
bridge.wait_frame
bare.full_init
platform.emit_header
```

绘图与 `bridge.pixel` 都写桥接帧缓冲。默认软件显示为 64×64。  
`bare.full_init` 确认输入与时间，并在显示未发布时建立软件帧缓冲。托管环境由装载器注入桥接。裸机由 stage2 编程 VBE，内核把线性帧缓冲发布到桥接。  
`window.show` 把帧缓冲发布到桥接协议。若 `wave_os.exe` 可用，装载侧打开窗口并把鼠标、按键扫描码、关闭事件写入输入队列。没有窗口助手时，显示仍可在内存帧缓冲上就绪，`keep` 不挂起。  
规则入口：`rules/bridge.wave`、`rules/bare_init.wave`、`rules/fate_adapt.wave`。  
`--elf`、`--pe`、`--macho` 只留给格式导出，默认产物仍是 Wave 文件。

#### GPU

静态版本与动态版本共用同一套 GPU 语句。向量元素是线性内存里的 64 位整数，步长 8 字节。

```
gpu on
  ⇒ 打开 GPU 加速

gpu off
  ⇒ 关闭 GPU 加速，改走 CPU

gpu.rule orbital entropy op add size N
  ⇒ orbital+entropy 映射 vector add
  ⇒ gravitational 映射 reduce sum
  ⇒ entropy+gravitational 映射 dot product
  ⇒ 规则基准数据：add 的 a[i]=i、b[i]=2i；sum 的 a[i]=i；dot 的 a[i]=b[i]=i+1

gpu.fill / gpu.add / gpu.mul / gpu.sub / gpu.sum / gpu.dot
  ⇒ 对 buf 做同样的并行运算

gpu.used()
  ⇒ 上一次运算是否真正在 GPU 上完成，是为 1，CPU 回退为 0
```

GPU 驱动接口由底座发布：`probe`、能力、计算提交、显示提交。程序启动时 GPU 默认打开，并立刻 `probe`。`gpu.probe()` 探测本机设备并选择后端：CUDA 可用则为 CUDA，否则为通用计算。显示后端是软件 OpenGL，裸机画到 VBE，托管画到帧缓冲。清屏、矩形和帧缓冲分配走像素填充任务。`gpu.ready()` / `gpu.backend()` / `gpu.vendor()` / `gpu.device()` / `gpu.vram()` / `gpu.display()` / `gpu.gl()` 读取这次探测。Val 的 Fate 按就绪状态、显存、显示后端和框架 GPU 使用适应统一场。设备就绪时，任务进入该后端。设备不可用时通用计算给出同一结果，`gpu.used()` 为 0。裸机 Val 只使用自己看见的 PCI 设备，不向宿主机提交 GPU 任务。无依赖的 `buf` 循环在长度至少 64 时降成同样的计算任务：填充、加减乘、求和。有依赖的循环仍走 CPU。`gpu off` 关闭设备提交，结果仍由通用计算给出。
`unified i` 选择 work-group：`i > 0.7` 为 512，`i < 0.3` 为 64，否则 256。

---

## 4. 推导与统一场选路

目标：x86-64 System V，Linux syscall。

动态版本：载荷在 `rax`，类型标签在 `rdx`。局部与全局槽宽 16 字节。

静态版本：整数在 `rax`。局部与全局槽宽 8 字节。

Stage 0 必须有一条场敏感等价路径：

- `i <= 0.7`：局部变量全部落在栈槽。循环为紧致标量循环。
- `i > 0.7`，动态版本：每个框的前 2 个局部变量驻留寄存器对 `(r12,r13)` 与 `(r14,r15)`，其余落栈。循环头 16 字节对齐。
- `i > 0.7`，静态版本：每个框的前 4 个局部变量驻留 `r12`–`r15`，其余落栈。循环头 16 字节对齐。

两条路径必须算出同一结果，但机器码必须不同。

`e`、`r` 在 Stage 0 解析并保存，不另开选路。

---

## 5. Wave 文件

编译产物是 Wave 文件。源码也叫 `.wave`，靠内容区分：源码是文本，产物以 `WAVE` 开头。

```
0x00  4  magic 'WAVE'
0x04  1  version = 4
0x05  1  flags = 0
0x06  2  entry offset，小端，相对文件开头，值为 16
0x08  8  reserved = 0
0x10  .. 机器码，随后是只读字符串
```

装载器把 `0x10` 之后的字节放到 `0x401000`，并映射线性内存 `0x600000`，长度 1 MiB。  
无时间戳，无随机填充。同一输入两次编译字节相同。

`--elf` 可作为独立 Linux x86-64 可执行文件导出（无 `./wave` 装载器时动态分配自动回退至线性内存 bump 分配器）；`--pe`、`--macho` 目前为实验性格式导出，不是 Wave 产物。

---

## 6. Stage 0 门禁

全部通过才算 Stage 0 完成。

| 门禁 | 要求 |
|---|---|
| hello | 打印 `Hello from Wave!\n` |
| assign | `2+3` 得 `5` |
| prec | `2*3+4=10`，`2+3*4=14` |
| when | `otherwise` 两路都正确 |
| loop | `0..2` 打印 `012` |
| fn | `add(10,20)=30` |
| fact | `5! = 120` |
| peek | `poke` 后 `peek` 读回 |
| buf | `buf` + 下标读写 |
| outnum | `out 42` 打印 `42\n` |
| file | 写出文件再读回 |
| field | 同一源码，`i=0.2` 与 `i=0.8` 机器码不同，运行结果相同 |
| fate | 动态版本 `fate on` 与 `fate off` 机器码不同，运行都打印 `same\n`；静态版本两者机器码相同 |
| fateloop | 动态循环求和得 `496`，Fate 有 tick，并 Collapse |
| fateoff | `fate off` 后循环求和得 `28`，`fate.on()` 与 `fate.collapsed()` 都为 `0` |
| det | 同一输入两次编译，Wave 文件字节相同 |
| wave | Wave 文件头合法，按 Wave 文件装载能跑通 hello |
| dtype | 同一变量先赋整数再赋字符串，打印字符串 |
| str | 字符串变量与字符串连接 |
| float | `1.5+2.25` 打印 `3.75` |
| array | `[10,20,30][1]` 得 `20` |
| object | `{x: 7, y: 8}.x` 得 `7` |
| len | `len("Wave")`、数组 `.length`、对象 `len` |
| print | 打印数组与对象 |
| scmp | 字符串字典序比较 |
| logic | `&&` `||` 与短路 |
| emit | `emit` 写出字节且不加换行 |
| putch | `putchar` 写出字节 |
| lvalue | 嵌套下标与字段赋值 |
| outcat | `out "Wa" + "ve"` 打印连接结果 |
| nest | `i=0.8` 时嵌套调用后，外层寄存器局部仍正确，得 `110` |
| gpu | `gpu.rule` 基准：add `0/3/765`，sum `32640`，dot `5625216`，且 `gpu.used()` 为 `1` |
| gbuf | `gpu.fill/add/sum/dot` 对 buf 运算正确，且 `gpu.used()` 为 `1` |
| gpuloop | 无依赖 buf 循环得到 `0/3/765/32640`，且 `gpu.used()` 为 `1` |
| tile | `tile.alloc` 写入后读回 `65`，四池，释放后用量回到 `0` |
| tileheap | 动态字符串与数组分配后 `tile.used()` 大于 `0` |
| use | `use tests/lang_use_lib` 后 `add1(41)` 得 `42` |
| db | `put/get/del/count` 与 `db.all` |
| pipe | `data -> transform -> output` 得 `202` |
| draw | 矩形、圆、线写入帧缓冲后读回颜色 |
| gui | `window.create` 与按钮渲染 |
| keep | `event.post` 后 `keep` 跑完处理并打印 `hit` / `done` |
| os | `bare.full_init` 后 `platform.probe` 得 `1`，`compat.probe` 与 `bridge.read` 得 `15`，时间就绪 |
| bridge | 绘图后显示就绪，宽高为 `64` |
| osmem | `buf` 起点不低于 `16384`，低地址 `poke`/`peek` 仍可用 |
| osbare | `use rules/bare_init` 后显示就绪，宽为 `64` |
| osfate | Fate 观测到显示、输入与像素 |
| osrules | `bridge_read_env` 得 `15`，`fate_adapt` 后打印 `adapt` |
| clipeek | `peek32` 读到宽 `64`，时间戳会前进 |
| clifs | 目录写入、读取、复制、列出后清理 |
| cli | `system/cli.wave echo hello` 打印 `hello` |
| cliuname | `uname` 打印 `Wave CLI x86_64` |
| clihelp | `help` 列出命令 |
| clirun | `sys.run` 运行 hello 并返回 `0` |
| val | `val/val.wave uname` 打印 `Val-OS Wave x86_64` |
| valecho | `echo hello` 打印 `hello` |
| valls | `ls val` 列出 Val 源文件 |
| valrun | Val 编译并运行 hello，返回 `0` |
| valfs | Wave 文件系统列出并清理 `hello.wave` |
| valboot | 首次 Fate 引导返回 `1` |
| valfast | 记忆有效时快速引导返回 `2` |
| valgpu | Val GPU 探测后 `gpu.used()` 为 `1` |
| valadapt | `mode` 把 Fate 上限改成 `65` 与 `80`，观察后画质大于 `0` |
| shadow | 函数参数（含递归）遮蔽同名全局变量，非参数全局仍可读写 |
| strloop | 10 万次循环求值字符串字面量，堆分配为 `0`（静态池零泄漏） |
| negfloat | `-0.5`、`-0.125`、`-3.75`、`-0.0` 正确保留负号并格式化输出 |
| intmin | `INT64_MIN`（`-9223372036854775808`）正确打印 |
| topret | 顶层 `-> 0` 干净结束主程序且不执行后续语句 |
| divzero | 整数除/模 0 以退出码 `1` 干净退出（不触发 SIGFPE） |
| intmindiv | `INT64_MIN / -1` 以退出码 `1` 干净退出（不触发 SIGFPE） |
| elfdyn | `--dynamic --elf` 产物不经 `./wave` 装载器独立运行并正确打印数组与对象 |

动态版本跑上表全部门禁。静态版本跑整数门禁：hello、assign、prec、when、loop、fn、fact、peek、buf、outnum、file、logic、emit、putch、nest、gpu、gbuf、gpuloop、tile、pipe、draw、gl、os、shadow、intmin、topret、divzero、intmindiv、field、fate、det、wave。静态版本编译 `dtype.wave` 必须失败。同一 `hello.wave` 的静态产物与动态产物字节必须不同。`db` 与 `gui` 需要动态值，静态版本拒绝。

运行结果以程序 stdout 与退出码（正常门禁 `rc == 0`，除零/溢出保护门禁 `rc == 1`）为准。
