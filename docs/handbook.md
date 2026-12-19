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
zig cc -target x86_64-linux-musl -static -fPIE -pie -std=c11 -O2 -o wave src/load.c src/lang_rt.c
zig cc -std=c11 -O2 -o wave_gpu.exe src/wave_gpu.c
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
out fate.ticks()
```

静态版本里 `fate on` 与 `fate off` 的机器码相同。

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

也可以对 `buf` 做 `gpu.fill` / `gpu.add` / `gpu.mul` / `gpu.sub` / `gpu.sum` / `gpu.dot`。GPU 不可用时走 CPU，结果相同，`gpu.used()` 为 0。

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

`keep` 维持窗口、组件和事件绑定。没有操作系统显示时，空事件队列会让 `keep` 返回。`keep.stop()` 结束循环。

---

## 14. 系统调用与文件

```wave
syscall.open(path, flags, mode)
syscall.read(fd, addr, len)
syscall.write(fd, addr, len)
syscall.close(fd)
syscall.exit(0)
```

`buf name size` 绑定线性内存。`peek` / `poke` 按字节访问。`argc` / `arglen` / `argbyte` 读进程参数。

---

## 15. 门禁

```
zig cc -std=c11 -O2 -o check.exe gates/check.c
check.exe
check.exe boot
```

动态版本、静态版本和自举固定点都必须通过。

---

## 16. 自举

`wavec.wave` 是用 Wave 写的整数编译器。

```
wave0 wavec.wave -o out/boot_c0.wave
wave out/boot_c0.wave wavec.wave out/boot_b1.wave
wave out/boot_b1.wave wavec.wave out/boot_b2.wave
```

`out/boot_b1.wave` 与 `out/boot_b2.wave` 字节相同。

---

## 17. 操作系统桥

装载器填写标准地址。程序只读写这些地址，或调用：

```wave
out platform.probe()
out compat.probe()
out bridge.read()
out bridge.ticks()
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

`platform.probe` 在本机 Linux 装载器上返回 `1`。  
`compat.probe` 返回设备位：显示 `1`，输入 `2`，时间 `4`。  
`buf` 从 `0x4000` 起分配，避免覆盖桥接协议。

`window.show` 发布帧缓冲。`wave_os.exe` 可用时打开窗口，`keep` 维持到关闭。没有窗口助手时，`keep` 在空事件队列后返回。

## 18. 文件

```
wave-stage0/
├── SPEC.md
├── README.md
├── docs/
│   ├── handbook.md
│   ├── SYNTAX.md
│   └── LANGUAGE_REFERENCE.md
├── src/                 编译器、装载器、运行时
├── rules/               use 入口
├── tests/               语言与运行时用例
├── gates/               门禁
├── wavec.wave           自举编译器
└── src/wave_os.c        窗口助手
```
