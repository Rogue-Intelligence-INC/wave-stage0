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

## 作用域

顶层名字是全局变量。函数参数和函数内新赋值的名字是局部变量，并遮蔽同名全局变量。

## 运算

- 整数 `/` 向零取整
- 任一端是浮点时先提升再运算
- 字符串 `+` 连接
- 字符串比较按无符号字节字典序
- `&&` / `||` 短路

## 输出

- `out "..."` 原样写出
- `out expr` 按类型打印并换行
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

GPU 状态在 `0xE0000`。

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
| `platform.probe` | 平台编号，本机为 `1` |
| `compat.probe` | 设备位：显示 1，输入 2，时间 4 |
| `bridge.read` | 读取桥接环境 |
| `bridge.ticks` | 时间戳 |
| `bridge.freq` | 频率 |
| `bridge.width` / `bridge.height` / `bridge.ready` | 显示状态 |
| `bridge.pixel(x, y, color)` | 写桥接帧缓冲 |
| `bridge.has_input` / `bridge.read_input` | 输入队列 |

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
| `0x4000` 起 | `buf` |
| `buf` 之后到 `0xCF000` | Tile 堆 |
| `0xD0000` | 全局变量 |
| `0xD8000` | Fate |
| `0xD9000` | Tile |
| `0xDA000` | 语言运行时 |
| `0xE0000` | GPU |
| `0xF0000` | 进程参数 |
