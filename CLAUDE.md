# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

HaloWatch：ESP32-S3 圆屏手表固件（Waveshare ESP32-S3-Touch-AMOLED-1.75C，466×466 AMOLED），外观与动效仿 Wear OS。
自研 Halo UI 库（`libraries/Halo/`）：自有显示/触摸驱动、TE 同步帧引擎、脏区重绘——静止不画帧，60 fps 无撕裂。
固件 unity-include 结构（`HaloWatch.ino` + 各屏 `.h`），Python 工具链生成资产，arduino-cli 构建。

## 关键约束

- **调用时机**：`update()` 核 1 每帧一次；`draw()` 双核各画半带（只碰 `hb.x0..hb.x1`）；
  flash/NVS 写只从 loop 任务发起——违反即掉帧或总线损坏。详见 `doc/全局约束.md`（编码前必读）
- **总线独占**：SPI2 归显示驱动；一切 I2C 经触摸驱动（`halo_i2c`），不引入 LVGL/Arduino_GFX 等第三方显示栈
- **构建参数不可随意改**：FQBN（32M flash、opi PSRAM、app5M_fat24M_32MB 分区、hwcdc/cdc）、
  ESP32 core 3.3.11、`--libraries libraries`；音乐分区 0x910000 与 `tools/halo_music.py` 联动；
  编译/烧录/串口监视命令见 `doc/全局约束.md` 第 5 节
- **Windows 大小写不敏感**：`doc/`（文档）与 `media/`（图片）不得再创建仅大小写不同的路径

## 文档目录（doc/）

`doc/` 下为详细材料，按模块细分；**`doc/模块/` 下每个模块目录必须包含《需求文档》和《技术文档》**。

**请按需读取对应细分目录文档，不要一次性全部读取。**

| 路径 | 说明 |
|---|---|
| `doc/README.md` | 文档目录总览与索引 |
| `doc/全局约束.md` | **【强制读取】编码约束，编码过程第一要求** |
| `doc/全局架构.md` | 模块结构、依赖方向、入口与核心数据流 |
| `doc/模块/显示驱动/` | CO5300 QSPI 面板驱动：分带 DMA、TE、亮度 |
| `doc/模块/触摸驱动/` | CST9217 触摸、共享 I2C 总线、PWR 键与电池 |
| `doc/模块/帧引擎/` | TE 时钟帧循环、脏区分带、双核绘制、trace、安全模式 |
| `doc/模块/绘制与UI组件/` | 图元/文字/图标、弹簧、手指、HaloItem、滚动换字 |
| `doc/模块/列表与导航/` | 卡片列表与 Wear OS 6 屏幕导航/过渡 |
| `doc/模块/电源与睡眠/` | 浅睡与唤醒源、运动唤醒、Always On 状态机 |
| `doc/模块/表盘/` | 主屏：滚动时钟、日期、天气牌 |
| `doc/模块/天气/` | 四城市分页天气屏（含演示数据） |
| `doc/模块/播放器与音频/` | ES8311/I2S、ffat 音乐分区、播放器屏、打包工具 |
| `doc/模块/设置/` | 设置屏、亮度滑条、锁屏、电池屏与 NVS 持久化 |
| `doc/模块/Wi-Fi/` | SoftAP 配网门户、NTP 对时、自动断电（net.h） |
| `doc/模块/应用外壳/` | `.ino` 装配：画廊、Pages、tick 顺序、命令 |
| `doc/模块/资产工具链/` | 字体/图标/图片构建工具与生成物 |
