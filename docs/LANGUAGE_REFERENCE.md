# Wave Language Reference

当前实现对照。门禁与冻结语义以 `SPEC.md` 为准。

## 类型

| 类型 | 动态版本 | 静态版本 |
|---|---|---|
| 整数 | 64 位有符号 | 64 位有符号 |
| 浮点 | IEEE 754 binary64 | 拒绝 |
| 字符串 | 一等值 | 仅字面量输出与打开文件 |
| 数组 | `[1, 2, 3]` | 拒绝 |
| 对象 | `{x: 10, y: 20}` | 拒绝 |

动态值的载荷在 `rax`，标签在 `rdx`。局部与全局槽宽 16 字节。静态值在 `rax`，槽宽 8 字节。

## 条件规则

`fn name(params) ? cond -> expr` 与函数体内的 `? cond -> expr` 都降成现有的条件返回。同名规则按书写顺序匹配，先成立者返回。没有匹配时返回 `0`，除非最后一条是不带 `?` 的默认结果。条件和结果里的副作用按这个顺序发生，未选中的结果不求值。`when` / `otherwise` 和 `fn name params { ... }` 仍然可用。

## 作用域

顶层名字是全局变量，函数可直接读写非参数全局变量。函数参数和函数内新赋值的名字是局部变量，其中函数参数始终遮蔽同名全局变量（含递归调用）。

## 运算

- 整数 `/` 向零取整；整数 `/`、`%` 运行期检查除零与 `INT64_MIN / -1`，触发时以退出码 `1` 干净退出
- 任一端是浮点时先提升再运算
- 字符串 `+` 连接；字符串字面量在启动时一次性拷入线性内存静态池，循环求值不消耗堆内存
- 字符串比较按无符号字节字典序
- `&&` / `||` 短路
- Wave v0.1.0-alpha.1 原生位运算 `&`、`|`、`^`、`<<`、`>>`；`>>` 为逻辑右移，移位次数按模 64 取值。优先级：`<<` / `>>` 低于加减、高于比较；`&`、`^`、`|` 依次低于比较、高于 `&&`。详见 [`WAVE_0_1_ALPHA_1_SPEC.md`](WAVE_0_1_ALPHA_1_SPEC.md)。
- Wave v0.1.0-alpha.1 编译期声明 `const`、`struct`（`Name.size` / `Name.field`）与 `opgroup`（`Name.count`）产生的名字可直接用于表达式。

## 输出

- `out "..."` 原样写出
- `out expr` 按类型打印并换行（支持 `INT64_MIN` 与 `(-1, 0)` 区间负浮点如 `-0.5`）
- `emit expr` 写出字符串字节，不换行
- `byte` / `putchar` 写出一个字节

## Fate

| 调用 | 含义 |
|---|---|
| `fate.on()` | 是否开启 |
| `fate.path()` | 当前路径 |
| `fate.collapsed()` | 是否已 Collapse |
| `fate.gain()` | 最近收益 |
| `fate.i()` | 当前信息密度千分比 |
| `fate.e()` | 当前能量千分比 |
| `fate.r()` | 当前关系千分比 |
| `fate.limit()` / `fate.limit(n)` | 读或写资源上限 |
| `fate.field(i, e, r)` | 写回场并同步 Tile |
| `fate.ticks()` | 观测次数 |

Fate 状态在线性内存 `0xD8000`。

## Tile

| 调用 | 含义 |
|---|---|
| `tile.alloc(size)` | 分配，返回偏移 |
| `tile.free(addr, size)` | 释放 |
| `tile.compact()` | 刷新用量 |
| `tile.ratio()` | 使用率千分比 |
| `tile.used()` | 已用字节 |
| `tile.size()` | 总字节 |
| `tile.pools()` | 池数，固定为 4 |

Tile 状态在 `0xD9000`。堆区到 `0xCF000`。

## GPU

向量元素是线性内存中的 64 位整数，步长 8 字节。

| 调用 | 含义 |
|---|---|
| `gpu.fill(buf, n, start, step)` | 填充 |
| `gpu.add/mul/sub(a, b, c, n)` | 向量运算 |
| `gpu.sum(a, n)` | 求和 |
| `gpu.dot(a, b, n)` | 点积 |
| `gpu.used()` | 上次是否真正走 GPU |
| `gpu.probe()` | 探测设备并选择 CUDA 或通用计算 |
| `gpu.ready()` | 计算设备是否就绪 |
| `gpu.backend()` | `1` CPU，`2` CUDA，`3` OpenGL，`4` 通用计算 |
| `gpu.vendor()` / `gpu.device()` | PCI 厂商与设备号 |
| `gpu.vram()` | 探测到的显存字节数 |
| `gpu.display()` | `1` VBE，`2` OpenGL，`3` 软件帧缓冲 |
| `gpu.gl()` | OpenGL 是否就绪 |
| `gl.init` / `gl.clear` / `gl.rect` / `gl.present` | 软件 OpenGL 显示 |

GPU 状态在 `0xE0000`。驱动接口由底座发布。启动时 GPU 默认打开。无依赖的 `buf` 循环、OpenGL 清屏和矩形、Val 引导向量运算都进入当前计算后端。裸机 Val 探测自己的 PCI 设备，计算走通用后端，显示走 VBE 上的软件 OpenGL。有依赖的循环仍走 CPU。`gpu off` 关闭设备提交。

## 语言运行时

语言状态在 `0xDA000`。

### db

| 写法 | 含义 |
|---|---|
| `db users` | 创建名为 users 的容器 |
| `db("users")` | 返回容器 |
| `users.put(k, v)` | 写入 |
| `users.get(k)` | 读取，缺失为 0 |
| `users.del(k)` | 删除 |
| `users.count` | 记录数 |
| `db.all` | 全部容器 |

### draw

| 写法 | 含义 |
|---|---|
| `draw.rect x y w h color` | 填充矩形 |
| `draw.circle x y r color` | 填充圆 |
| `draw.line x1 y1 x2 y2 color` | 直线 |
| `draw.text x y text color` | 文字 |
| `draw.render` | 提交当前图形与组件 |
| `draw.save "file.ppm"` | 写 PPM |
| `draw.get(x, y)` | 读像素 |
| `draw.a_rect(rx, ry, rw, rh, color)` | 代数坐标矩形 |

默认帧缓冲 64×64。`window.create` 可改尺寸，上限 320×240。

### gui

| 写法 | 含义 |
|---|---|
| `window.create(title, w, h)` | 创建窗口对象并设置帧缓冲 |
| `window.title "..."` | 标题 |
| `window.size w h` | 尺寸 |
| `window.show` | 渲染并标记可见 |
| `component.button(...)` | 按钮 |
| `component.input(...)` | 输入框 |
| `gui.render_all` | 渲染组件 |

### keep

| 写法 | 含义 |
|---|---|
| `keep` | 事件循环 |
| `keep.stop()` | 请求结束 |
| `event.post(name)` | 投入软件事件 |
| `on.click target { ... }` | 绑定点击处理 |

## 操作系统桥

| 写法 | 含义 |
|---|---|
| `platform.probe` | 平台编号。Linux `1`，macOS `2`，其余 `3` |
| `platform.syscall_base` | 系统调用基数 |
| `platform.emit_header` | 返回当前平台编号 |
| `compat.probe` | 设备位：显示 1，输入 2，时间 4，存储 8，网络 16，音频 32 |
| `bridge.read` | 显示未就绪返回 `0`，否则返回设备位 |
| `bridge.ticks` | 毫秒时间戳 |
| `bridge.freq` | 频率，当前为 1000 |
| `bridge.width` / `bridge.height` / `bridge.ready` | 显示状态 |
| `bridge.pixel(x, y, color)` | 写桥接帧缓冲 |
| `bridge.has_input` / `bridge.read_input` | 输入队列 |
| `bridge.wait_frame` | 等到约一帧时间 |
| `bare.full_init` | 确认协议并发布软件显示 |
| `fate.observe` | 从桥接协议观测显示、输入、像素与帧时间 |
| `fate.has_display` / `fate.has_input` / `fate.pixels` | 最近一次观测 |
| `fate.quality` / `fate.batch` | 适应后的画质与批大小 |
| `fate.e` / `fate.r` / `fate.limit` / `fate.field` | 场、上限与 Tile 同步 |

| 偏移 | 名称 |
|---|---|
| `0x1000` | DISPLAY_FB |
| `0x1004` | DISPLAY_WIDTH |
| `0x1008` | DISPLAY_HEIGHT |
| `0x100C` | DISPLAY_PITCH |
| `0x1010` | DISPLAY_FORMAT |
| `0x1014` | DISPLAY_READY |
| `0x2000` | INPUT_BUFFER |
| `0x2004` | INPUT_HEAD |
| `0x2008` | INPUT_TAIL |
| `0x200C` | INPUT_READY |
| `0x3000` | TIME_TICKS |
| `0x3004` | TIME_FREQ |

## 命令行

| 写法 | 含义 |
|---|---|
| `peek32(addr)` | 读 32 位小端 |
| `poke32(addr, val)` | 写 32 位小端 |
| `fs.list(path)` | 目录项数组 |
| `fs.cwd()` | 当前目录 |
| `fs.read(path)` / `fs.write(path, text)` | 读写文件 |
| `fs.mkdir` / `fs.remove` / `fs.chdir` / `fs.copy` | 目录与文件操作 |
| `sys.run(path)` | 运行 Wave 文件 |
| `sys.compile(src, dst)` | 调用 `wave0` 或 `wave0.exe` 编译 |
| `sys.pid()` | 当前进程号 |
| `syscall.mkdir/rmdir/unlink/chdir/getcwd/rename/getdents/stat` | 原始系统调用 |
| `syscall.getpid/fork/wait/exec/exec2/exec4` | 进程 |
| `syscall.lseek/gc/setuser/preserve` | 卷定位、回收、用户与保护 |
| `syscall.hw(op, a, b)` | 裸机 PCI、MMIO、端口和物理内存 |
| `peek64(addr)` / `poke64(addr, val)` | 读或写 64 位小端 |

| `fate.e()` / `fate.r()` | 读 Fate 场 |
| `fate.limit()` / `fate.limit(n)` | 读或写资源上限 |
| `fate.field(i, e, r)` | 写回场并同步 Tile |

命令行系统：`system/cli.wave`。  
Val OS：`val/val.wave`。宿主卷是 `out/val.vol`，格式 VALVOL2。裸机平台编号为 `3`。网络、USB、提示音和附属磁盘由 `val/*.wave` 完成。

## Wave 文件

```
0x00  4  magic 'WAVE'
0x04  1  version = 4
0x05  1  flags = 0
0x06  2  entry offset = 16
0x08  8  reserved = 0
0x10  .. 机器码，随后是只读字符串
```

装载器把代码放到 `0x401000`，线性内存放到 `0x600000`，长度 1 MiB。

## 线性内存

| 偏移 | 用途 |
|---|---|
| `0x0000`–`0x3FFF` | 操作系统桥 |
| `0x4000` 起 | `buf` 与静态字符串字面量池 |
| 池之后到 `0xCF000` | Tile 堆（独立 `--elf` 无装载器时自动回退至 `0xCF000` bump 分配器） |
| `0xD0000` | 全局变量 |
| `0xD8000` | Fate |
| `0xD9000` | Tile |
| `0xDA000` | 语言运行时 |
| `0xE0000` | GPU |
| `0xF0000` | 进程参数 |
