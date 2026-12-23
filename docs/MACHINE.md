# Wave 机器映像接口

通过 `use system/x86` 引入机器操作。按需 `use system/elf_object`。用动态 Wave 编译并在 x86-64 Linux 或 WSL 运行映像生成程序。目标机器不运行生成程序。

- `system/machine.wave` 沿用 wavec 的字节写入和前向回填思路，结合 wave-bin 的平坦二进制输出与 wave-asm 的符号输出方式。它按名称登记符号，重复定义、未解析引用、越界位移和容量不足会中止生成。
- `system/x86.wave` 支持当前 Val-OS 使用的 16、32、64 位指令子集。裸入口从 `mark` 位置直接生成，不附加普通函数栈帧。寄存器按照目标调用约定显式保存。静态 Wave v4 的七字入口使用 `native_entry`。调用方确保权限、段和栈有效。
- `system/elf_object.wave` 将同一组符号和回填项写为 x86-64 ET_REL。通过 `write_object` 写出前须设置已初始化数据起点和 `zero_base`，并对齐 BSS。内核按既有物理布局运行，可重定位对象本身不赋予整个系统任意装载能力。

## 最小机器码生成

```wave
use system/x86

image(0x200000, 64)
mark("entry")
literal(32, rax, 42)
return_near()
finish("entry.bin")
map_file("entry.map")
```

`image` 重置当前输出的符号表和回填项。`mode` 切换后续编码模式，目标 CPU 模式切换仍由引导代码负责。当前宿主生成器在线性内存中保留 589824 字节的映像缓冲、2048 个符号、32768 字节名称区和 4096 个回填项。目标引导布局另有更小的物理上限。这些构建期容量与运行时处理器数量无关。
