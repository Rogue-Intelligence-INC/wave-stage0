# Wave Syntax

当前实现的语法。完整语义见 `SPEC.md`。

## 记号

- 换行结束语句
- 空格与 Tab 分隔
- `#` 起到行尾是注释
- 整数：十进制或 `0x` 十六进制
- 浮点：带小数点，例如 `3.14`
- 字符串：`"hello"`，支持 `\n` `\t` `\r` `\\` `\"` `\xHH`

## 语句

```
x = expr
a[i] = expr
o.x = expr
out "text"
out expr
emit expr
byte(expr)
putchar(expr)
buf name size
const NAME = expr
struct Name { field: type ... }
opgroup Name(params) { variant ... }
fate { prefer(...) ... }
poke(addr, val)
poke32(addr, val)
peek(addr)
peek32(addr)
when cond { ... }
when cond { ... } otherwise { ... }
loop { ... }
break
-> expr
return expr
fn name params { ... }
fn name(params) { ... }
fn name params ? cond -> expr
fn name(params) ? cond -> expr
fn name params -> expr
? cond -> expr
name(args)
obj.method(args)
unified { i: v  e: v  r: v }
fate on
fate off
limit N
use path
db name
db name hint="cache"
data -> transform -> output
draw.rect x y w h color
draw.circle x y r color
draw.line x1 y1 x2 y2 color
draw.text x y text color
draw.render
draw.save "file.ppm"
window.create("title", w, h)
window.show
component.button("id", x, y, w, h, "text")
component.input("id", x, y, w, h)
gui.render_all
on.click target { ... }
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
fate.e()
fate.r()
fate.limit()
fate.limit(n)
fate.field(i, e, r)
fs.list(path)
fs.cwd()
sys.run(path)
syscall.fork()
syscall.wait(pid)
syscall.exec2(path, arg)
gpu on
gpu off
gpu.rule orbital entropy op add size 256
```

## 表达式

优先级从高到低：

1. 原子：整数、浮点、字符串、数组、对象、名字、调用、`(expr)`
2. 后缀：`expr[index]`、`expr.field`、`expr.length`、`expr.method(args)`
3. `*` `/` `%`
4. `+` `-`
5. `==` `!=` `<` `>` `<=` `>=`
6. `&&`
7. `||`

## 调用

普通调用必须带括号：`add(10, 20)`。  
方法调用：`users.put("a", 1)`。  
`draw` / `window` / `component` / `button` 也接受空格参数：

```wave
draw.rect 0 0 8 8 255
window.size 32 32
button btn_ok "OK" 2 2 12 8 0x2ECC71
```

## 返回与管道

语句开头（函数内返回值；顶层使用时干净结束主程序并退出 `0`）：

```wave
-> n + 1
return n + 1
```

条件规则降成同样的返回：

```wave
fn abs(x) ? x >= 0 -> x
fn abs(x) ? x < 0 -> -x
```

同名规则按顺序匹配。没有匹配且没有默认结果时返回 `0`。

语句中间：

```wave
data -> transform -> output
```

## 保留开头

这些名字作为语句开头时进入对应语言或运行时路径：

`fn` `when` `loop` `break` `return` `out` `emit` `byte` `buf` `peek` `poke` `unified` `fate` `limit` `gpu` `use` `db` `keep` `draw` `gui` `graphics` `window` `component` `button` `on` `event`

`platform` `compat` `bridge` 进入操作系统桥。
`blackhole` `MeshBrain` `MultiNova` `BaseForce` `TileQuattro` 仍拒绝。

## Wave v0.1.0-alpha.1

完整规格见 [`WAVE_0_1_ALPHA_1_SPEC.md`](WAVE_0_1_ALPHA_1_SPEC.md)。

- 位运算：`&`、`|`、`^`、`<<`、`>>`（`>>` 为逻辑右移）。
- `const NAME = expr`：编译期常量，可用于表达式和 `buf` 大小。
- `struct Name { field: type ... }`：紧凑布局，生成 `Name.size` 与 `Name.field`。
- `opgroup Name(params) { variant ... }`：生成 `Name.count`、`Name_select` 与 `Name`。
- `fate { ... }`：作用域 Fate 帧，块首可写 `prefer` / `limit` / `observe` / `field`。
- `mem.r8` / `mem.w8` / `mem.r32` / `mem.w32` / `mem.r64` / `mem.w64`、`io.out`、`io.byte`：既有内存与输出操作的规范别名。
