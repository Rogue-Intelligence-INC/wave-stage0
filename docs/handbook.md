# Wave Handbook

Wave 是把组合规则转译为机器行为的语言。源码经过规则重写，得到规范算子树，再推导成 x86-64，产物是 Wave 文件。

本手册描述当前实现。语义以 `SPEC.md` 为准。

---

## 1. 它是什么

```
Wave 源码
  → lexer / parser
  → rule rewrite
  → derive x86-64
  → Wave 文件
```

同一套管线有两个版本：

| 版本 | 开关 | 值 | Fate |
|---|---|---|---|
| 动态 | `--dynamic`（默认） | 整数、浮点、字符串、数组、对象 | 默认开启，运行时观测并 Collapse |
| 静态 | `--static` | 64 位整数 | 关闭，机器码固定 |

两个版本都输出 Wave 文件，由装载器 `wave` 运行。

---

## 2. 构建与运行

```
zig cc -std=c11 -O2 -o wave0.exe src/main.c src/lex.c src/parse.c src/rewrite.c src/derive.c src/derive_s.c src/gpu_emit.c src/fate_emit.c src/tile_emit.c src/lang_emit.c src/runtime.c src/emit.c
zig cc -target x86_64-linux-musl -static -fPIE -pie -std=c11 -O2 -o wave src/load.c src/lang_rt.c src/gpu_drv.c
zig cc -target x86_64-linux-musl -static -fPIE -pie -std=c11 -O2 -o wave0 src/main.c src/lex.c src/parse.c src/rewrite.c src/derive.c src/derive_s.c src/gpu_emit.c src/fate_emit.c src/tile_emit.c src/lang_emit.c src/runtime.c src/emit.c
zig cc -std=c11 -O2 -o wave_gpu.exe src/wave_gpu.c src/gpu_cuda.c
zig cc -std=c11 -O2 -o wave_gpud.exe src/wave_gpud.c src/gpu_cuda.c -lws2_32
```

```
wave0.exe program.wave -o out/program.wave
wave0.exe program.wave --static -o out/program_s.wave
```

在 WSL 中运行：

```
./wave out/program.wave
```

---

## 3. 基础语法

换行结束语句。`#` 起到行尾是注释。

```wave
x = 42
name = "Wave"
out "Hello from Wave!\n"
out x
```

函数：

```wave
fn add a b {
    -> a + b
}

out add(10, 20)
```

控制：

```wave
when x > 10 {
    out "big\n"
} otherwise {
    out "small\n"
}

i = 0
loop {
    when i >= 3 { break }
    out i
    i = i + 1
}
```

语句开头的 `->` 与 `return` 表示返回。语句中间的 `a -> b -> c` 是管道。

---

## 4. 动态值

动态版本的变量可以改类型。

```wave
x = 1
x = "Wave"
out x

xs = [10, 20, 30]
out xs[1]

o = {x: 7, y: 8}
out o.x
out len("Wave")
```

静态版本只接受整数。字符串只能作为 `out` / `emit` / `syscall.open` 的字面量。

---

## 5. 统一场

```wave
unified {
    i: 0.5
    e: 0.5
    r: 0.5
}
```

`i` `e` `r` 分别是信息密度、熵梯度、关系强度。它们选择等价推导路径，不改变加法还是减法。`i > 0.7` 时局部变量更多驻留寄存器，循环头 16 字节对齐。

---

## 6. Fate

动态版本默认 `fate on`。Fate 测量循环耗时和 GPU 使用，在两条等价路径之间选路，边际收益下降后 Collapse。

```wave
fate on
fate off
limit 80

out fate.on()
out fate.path()
out fate.collapsed()
out fate.gain()
out fate.i()
out fate.e()
out fate.r()
out fate.limit()
out fate.ticks()
fate.field(500, 500, 500)
fate.limit(70)
```

静态版本里 `fate on` 与 `fate off` 的机器码相同。`fate.field` 同时写 Fate 场和 Tile 选池。

---

## 7. Tile

Tile 是四池内存管理器：BlackHole、MeshBrain、MultiNova、BaseForce。

```wave
a = tile.alloc(16)
poke(a, 65)
out peek(a)
tile.free(a, 16)
out tile.pools()
out tile.used()
```

动态版本的字符串、数组、对象也从 Tile 分配。Fate 用 `tile.ratio()` 观察使用率。

---

## 8. GPU

```wave
gpu on
gpu.rule orbital entropy op add size 256
out gpu.c0()
out gpu.used()
```

也可以对 `buf` 做 `gpu.fill` / `gpu.add` / `gpu.mul` / `gpu.sub` / `gpu.sum` / `gpu.dot`。启动时 GPU 默认打开，`gpu.probe()` 选择 CUDA 或通用计算后端。无依赖且长度至少 64 的 `buf` 循环会降成同样的计算任务。显示走 `gl.init` / `gl.clear` / `gl.rect` / `gl.present`，清屏和矩形由像素填充任务完成。GPU 设备不可用时通用计算给出同一结果，`gpu.used()` 为 0。有依赖的循环仍走 CPU。

---

## 9. 模块

```wave
use rules/db
use tests/lang_use_lib
```

`use` 在编译期并入目标 Wave 源码。查找顺序：当前文件目录、当前文件目录加 `.wave`、工作目录、工作目录加 `.wave`。

---

## 10. 数据库

```wave
db users
users.put("a", 7)
out users.get("a")
out users.count
users.del("a")
out db.all.length
```

也可以写：

```wave
users = db("users")
users.put("key", 11)
```

容器由 Fate 记录访问，存储走 Tile。

---

## 11. 管道

```wave
fn transform n {
    -> n + 1
}

fn output n {
    -> n * 2
}

data = 100
data -> transform -> output
out data
```

`data -> transform -> output` 等于 `data = output(transform(data))`。

---

## 12. 图形

```wave
draw.rect 0 0 8 8 255
draw.circle 16 16 3 128
draw.line 0 20 10 20 64
draw.text 2 2 "OK" 255
draw.render
out draw.get(0, 0)
draw.save "out/lang_draw.ppm"
```

代数坐标使用 0.0–1.0：

```wave
draw.a_rect(0.1, 0.1, 0.5, 0.4, 0x3498DB)
draw.a_circle(0.5, 0.5, 0.1, 0xE74C3C)
```

帧缓冲由 Tile 分配。`draw.save` 写出 PPM。

---

## 13. GUI 与 keep

```wave
w = window.create("t", 32, 32)
component.button("btn1", 2, 2, 12, 8, "OK")
component.input("in1", 2, 14, 16, 8)
gui.render_all
out w.width
```

```wave
on.click btn {
    out "hit\n"
}
event.post("btn")
keep
out "done\n"
```

`keep` 维持窗口、组件和事件绑定，并从桥接输入队列取事件。没有窗口助手时，空事件队列会让 `keep` 返回。`keep.stop()` 或 Esc 结束循环。

---

## 14. 系统调用与文件

```wave
syscall.open(path, flags, mode)
syscall.read(fd, addr, len)
syscall.write(fd, addr, len)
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
syscall.exit(0)
```

`buf name size` 绑定线性内存。`peek` / `poke` 按字节访问。`peek32` / `poke32` 按 32 位访问。`argc` / `arglen` / `argbyte` 读进程参数。

动态版本还可以用 `fs.list` `fs.cwd` `fs.read` `fs.write` `fs.mkdir` `fs.remove` `fs.chdir` `fs.copy`，以及 `sys.run` `sys.compile` `sys.pid`。

---

## 15. 门禁

```
zig cc -std=c11 -O2 -o check.exe gates/check.c
check.exe
check.exe boot
```

动态版本、静态版本、CLI、Val OS、独立 `--elf`（`elfdyn`）、7 项回归门禁（`shadow` / `strloop` / `negfloat` / `intmin` / `topret` / `divzero` / `intmindiv`）与自举不动点都必须通过；门禁同时校验 stdout 与退出码（正常 `rc == 0`，除零/溢出保护 `rc == 1`）。

---

## 16. 自举

`wavec.wave` 是用 Wave 写的整数子集编译器（支持函数参数遮蔽同名全局变量）。

```
wave0.exe wavec.wave -o out/boot_c0.wave
./wave out/boot_c0.wave wavec.wave out/boot_b1.wave
./wave out/boot_b1.wave wavec.wave out/boot_b2.wave
```

`out/boot_b1.wave` 与 `out/boot_b2.wave` 字节完全相同。Wave v0.1.0-alpha.1 全语法自举（2026-12-29，含 `struct`、作用域 `fate { ... }` 与 `opgroup`）之后为 90,442 字节，SHA256 `833b365e0aab5e49e6762f2137d7a57686ca43b18b624f660f0faaff50cbc68e`；历史值为 2026-12-28 阶段 4 的 70,179 字节（`4112e7f1…bfa41f`）、2026-12-22 的 57,121 字节（`d3bb6f03…7c33`）与 2026-12-20 的 53,524 字节（`1ABF7629…5351`）。完整动态语言自举为 Stage 2 目标，路线见 [`BOOTSTRAP.md`](BOOTSTRAP.md)。

---

## 16a. Wave v0.1.0-alpha.1

Wave v0.1.0-alpha.1 增加原生位运算、编译期 `const`、紧凑布局 `struct`（`Name.size` / `Name.field`）、统一 intrinsic 注册表与 `mem.*` / `io.*` 别名、作用域 `fate { prefer(...); limit(...); observe(...); field(i, e, r) ... }`、一等 `opgroup`，以及重复函数和函数与全局变量、`buf`、`const` 等重名的 `file:line` 硬报错。完整规格见 [`WAVE_0_1_ALPHA_1_SPEC.md`](WAVE_0_1_ALPHA_1_SPEC.md)。

```wave
const MASK = (1 << 4) - 1

struct Slot {
    gen: u32
    score: u64
}

out (0xF0 & 0x3C) | MASK
out Slot.size
out Slot.score
```

---

## 17. 操作系统桥

装载器填写标准地址。程序只读写这些地址，或调用：

```wave
bare.full_init
out platform.probe()
out compat.probe()
out bridge.read()
out bridge.ticks()
fate.observe()
```

| 偏移 | 含义 |
|---|---|
| `0x1000` | 帧缓冲偏移 |
| `0x1004` | 宽 |
| `0x1008` | 高 |
| `0x100C` | 行字节数 |
| `0x1010` | 格式 |
| `0x1014` | 显示就绪 |
| `0x2000` | 输入队列偏移 |
| `0x2004` | 头 |
| `0x2008` | 尾 |
| `0x200C` | 输入就绪 |
| `0x3000` | 时间戳 |
| `0x3004` | 频率 |

`platform.probe` 用 getpid 探测。本机 Linux 装载器返回 `1`。  
`compat.probe` 返回设备位：显示 `1`，输入 `2`，时间 `4`，存储 `8`。显示发布后为 `15`。  
`bridge.read` 在显示未就绪时返回 `0`。  
`bare.full_init` 确认协议，并在需要时发布 64×64 软件显示。  
绘图读写桥接帧缓冲。`keep` 与 `event.poll` 消费桥接输入队列。按键以扫描码进入队列，Esc 为 `0x01`。  
Fate 用 `fate.observe` 读取显示、输入、像素和帧时间。  
`buf` 从 `0x4000` 起分配，避免覆盖桥接协议。

`window.show` 发布帧缓冲。`wave_os.exe` 可用时打开窗口，`keep` 维持到关闭或 Esc。没有窗口助手时，`keep` 在空事件队列后返回。  
规则文件：`rules/bridge.wave`、`rules/bare_init.wave`、`rules/fate_adapt.wave`。

## 18. 命令行系统

GUI 先不做。完整命令行系统在 `system/cli.wave`。

```
wave0.exe system/cli.wave -o out/cli.wave
```

在 WSL 中：

```
./wave out/cli.wave
./wave out/cli.wave echo hello
./wave out/cli.wave ls
```

命令：`help` `ls` `cd` `pwd` `cat` `mkdir` `rm` `cp` `mv` `echo` `uname` `free` `fate` `probe` `time` `pid` `run` `compile` `clear` `exit`。

`peek32(addr)` 按 32 位读取桥接字段。读 `0x3000` 时时间戳会刷新。

## 19. Val OS

Val OS 的当前源码在 Valhalla 仓库的 `val-os/`。本仓库的 `val/` 保留同一套 Wave 系统，供语言门禁使用。C 只保留编译器、装载器、BIOS 引导、启动盘 VALVOL2 读写，以及 `syscall.hw` 的 PCI、MMIO、端口和物理字节搬运。网络、USB、提示音和附属磁盘由 Wave 驱动完成。

```
wave0.exe val/val.wave -o out/val.wave
```

在 WSL 中：

```
./wave out/val.wave
./wave out/val.wave uname
./wave out/val.wave ls val
```

交互启动走 Fate 引导：唤醒、读记忆、探测硬件、初始化四池、探测 GPU，再跳到内核。宿主 Val 把文件和 Fate 记忆放进自己的卷 `out/val.vol`。硬件未变时走快速引导。当前宿主已经是 64 位，引导记录这一模式。登录用户是 `val` / `val`、`root` / `root`、`guest` / `guest`。

裸机不经过 Linux。BIOS 引导扇区装入 stage2，stage2 设置 VBE、打开 A20、进入保护模式和长模式，内核提供 Wave 所需的 syscall 与桥接。时间戳是毫秒，频率是 1000。

```
zig cc -target x86_64-freestanding-none -nostdlib -static -no-pie -Wl,-T,src/bare/boot.ld -o out/boot.elf src/bare/boot.S
zig objcopy -O binary out/boot.elf out/boot.bin
zig cc -target x86_64-freestanding-none -nostdlib -static -no-pie -Wl,-T,src/bare/stage2.ld -o out/stage2.elf src/bare/stage2.S
zig objcopy -O binary out/stage2.elf out/stage2.bin
zig cc -target x86_64-freestanding-none -ffreestanding -fno-stack-protector -fno-builtin -fno-sanitize=undefined -fno-pic -mno-red-zone -mgeneral-regs-only -nostdlib -static -no-pie -Wl,-T,src/bare/kernel.ld -o out/valkern.elf src/bare/start.S src/bare/kernel.c src/bare/dev.c src/bare/gpu_drv.c src/bare/blk.c
zig objcopy -O binary out/valkern.elf out/valkern.bin
zig cc -std=c11 -O2 -o mkimg.exe src/bare/mkimg.c
wave0.exe val/val.wave -o out/val.wave
mkimg.exe out/boot.bin out/stage2.bin out/valkern.bin out/val.wave out/valos.img
qemu-system-x86_64 -drive file=out/valos.img,format=raw,if=ide -boot c -m 128 -vga std -serial stdio
```

串口会依次出现 `Val boot 16`、`Val stage2`、`VBE ready`、`Val boot 32`、`Val boot 64`，校准后的 TSC、PCI GPU、`HW sata/nvme/usb/net`，磁盘后端，设备清单 `DEV`，以及 `SVC wave`，然后进入 Val 登录。`hw` 列出每个设备的位置、厂商、类别、通用驱动和绑定结果。`drivers` 让 Fate 按这次清单再适应一次。内核优先用 ATA 读写启动盘后部的 VALVOL2 卷；没有 ATA 时改用 AHCI 或 NVMe。文件和 Fate 记忆在重启后保留。网络、USB、提示音和附属磁盘由 Wave 驱动完成：`net` 打印地址，`ping` 探测网关，`usb` 列出已枚举设备，`disk` 读取 NVMe 与 USB 扇区，`audio` 播放提示音。驱动源码用命名状态函数、`buf` 下标和十六进制物理地址书写。裸机 `run` 装入另一个 Wave 文件，子程序退出后回到 shell；`compile` 运行卷上的 `/wavec.wave`。内核扫描自己的 PCI 总线并发布 GPU 接口。空白虚拟机上的显示适配器走通用计算后端，Fate 引导后 `gpu.used()` 为 1。看见 NVIDIA 设备时映射寄存器；虚拟机没有可提交的 CUDA 设备时计算仍走通用后端。当前裸机入口是命令行登录和 shell。

Val 的文件格式是 **VALVOL2**：超级块 `VALVOL02`，128 个 Fate 容器，数据放在 extent 堆。宿主实现是 `val/vol.wave`，卷文件是 `out/val.vol`。`val/store.wave` 为每个容器保存路径、命中、写入、关系、重要性、池和介质，最多 128 个槽。Fate 按当前场决定进哪个 Tile 池，以及热数据留在内存、冷数据留在磁盘，还是混合。热容器缓存真实文件字节。随后最多四轮观察、改场、迁移和压缩，直到放置不再改进。`ls` 打印名字、池、介质和重要性。放置表写在卷上的 `out/val_store.mem`，Fate 记忆写在 `out/val_fate.mem`，格式是 `VALEXP01`。`rm` 先标记待删除，`gc` 回收，`preserve` 保护容器。`cat` 遇到 Wave 文件、体验文件或卷时报告类型。裸机启动只读卷上的容器元数据，打开文件时再装入字节。

| 文件 | 作用 |
|---|---|
| `val/val.wave` | 入口 |
| `val/boot.wave` | Fate 引导与持久记忆 |
| `val/kernel.wave` | 决策、适应、模式 |
| `val/gpu.wave` | GPU 探测 |
| `val/dev.wave` | 设备清单 |
| `val/driver.wave` | Fate 自适应通用驱动 |
| `val/store.wave` | Fate 存储调度与多轮优化 |
| `val/fs.wave` | 目录与文件。宿主走 VALVOL2，裸机走内核 syscall |
| `val/vol.wave` | 宿主 VALVOL2 卷 |
| `val/proc.wave` | 宿主 `fork` / `exec`，裸机嵌套运行 Wave 文件 |
| `val/user.wave` | 登录与 uid |
| `val/hw.wave` | 裸机 PCI、MMIO、端口和物理内存 |
| `val/net.wave` | Wave 写的 e1000、DHCP、ICMP |
| `val/usb.wave` | Wave 写的 xHCI、HID、大容量存储 |
| `val/audio.wave` | Wave 写的 AC97 提示音 |
| `val/disk.wave` | Wave 写的 AHCI、NVMe 扇区读写 |
| `val/svc.wave` | 启动后拉起 Wave 网络、USB、音频和附属磁盘 |
| `val/shell.wave` | 命令行 |

命令：`help` `ls` `cd` `pwd` `cat` `mkdir` `rm` `cp` `mv` `echo` `uname` `ps` `top` `free` `fate` `mode` `gpu` `store` `preserve` `gc` `organize` `net` `ping` `audio` `usb` `disk` `hw` `drivers` `boot` `probe` `time` `pid` `run` `compile` `clear` `exit`。

`mode performance` 把 Fate 上限设为 `65`，`balanced` 为 `70`，`powersave` 为 `80`。每条命令后 Fate 再观察桥接并按画质、批大小和 Tile 使用率适应，同时对存储做多轮优化。`store` 打印容器数、优化轮次、迁移次数、当前池和介质。

## 20. 文件

```
wave-stage0/
├── SPEC.md
├── README.md
├── docs/
│   ├── handbook.md
│   ├── SYNTAX.md
│   ├── LANGUAGE_REFERENCE.md
│   ├── WAVE_0_1_ALPHA_1_SPEC.md
│   ├── BOOTSTRAP.md
│   └── MACHINE.md
├── src/                 编译器、装载器、运行时、CUDA 会话
├── rules/               use 入口，含 bridge / bare_init / fate_adapt
├── tests/               语言与运行时用例
├── gates/               门禁
├── system/cli.wave      命令行系统
├── src/bare/            BIOS 引导、stage2、裸机内核与镜像打包
├── val/                 Wave 写的 Val OS，含 Fate 引导与 GPU
├── wavec.wave           自举编译器
└── src/wave_os.c        窗口助手
```
