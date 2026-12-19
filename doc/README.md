# 文档目录说明

本目录存放项目详细材料，按模块细分。`doc/模块/` 下每个模块目录必须包含：

- `需求文档.md`：功能需求、交互行为、当前状态与待办
- `技术文档.md`：代码位置、实现方案、数据流、修改指引

## 目录索引

| 路径 | 说明 | 主要代码位置 |
|---|---|---|
| `全局约束.md` | **强制约束，编码前必须读取，编码过程第一要求** | - |
| `全局架构.md` | 模块结构、依赖方向、入口与核心数据流 | - |
| `模块/显示驱动/` | CO5300 QSPI 面板驱动：分带 DMA、TE、亮度 | `libraries/Halo/src/halo_display.cpp` |
| `模块/触摸驱动/` | CST9217 触摸 + 共享 I2C 总线（AXP2101 按键/电池） | `libraries/Halo/src/halo_touch.cpp` |
| `模块/帧引擎/` | TE 时钟帧循环、脏区分带、双核绘制、trace、安全模式 | `libraries/Halo/src/halo_core.cpp`、`halo_frame.cpp` |
| `模块/绘制与UI组件/` | 图元/文字/图标、弹簧、手指状态机、HaloItem、HaloRoll | `libraries/Halo/src/halo_draw.cpp`、`halo_ui.cpp`、`halo_roll.cpp` |
| `模块/列表与导航/` | 卡片列表（TransformingLazyColumn）、Wear OS 6 屏幕导航 | `libraries/Halo/src/halo_list.cpp`、`halo_nav.cpp` |
| `模块/电源与睡眠/` | 浅睡与唤醒源、QMI8658 运动唤醒、Always On 状态机 | `libraries/Halo/src/halo_power.cpp`、`HaloWatch/power.h` |
| `模块/表盘/` | 主屏：滚动换字时钟、日期、天气牌 | `HaloWatch/face.h` |
| `模块/天气/` | 四城市分页天气屏（与表盘共享演示数据） | `HaloWatch/weather.h` |
| `模块/播放器与音频/` | ES8311/I2S 出声、ffat 分区音乐、播放器屏、打包工具 | `libraries/Halo/src/halo_audio.cpp`、`HaloWatch/player.h`、`music.h` |
| `模块/设置/` | Settings 屏、亮度滑条、锁屏、电池屏与历史 | `HaloWatch/settings.h`、`display.h`、`battery.h` |
| `模块/Wi-Fi/` | SoftAP 手机配网、NTP 对时、对时后自动断 | `HaloWatch/net.h` |
| `模块/应用外壳/` | `.ino` 装配：画廊、Pages、tick 顺序、命令接线 | `HaloWatch/HaloWatch.ino` |
| `模块/资产工具链/` | 字体/图标/图片 → halo_assets.* 的 PC 构建工具 | `tools/halo_assets.py`、`HaloWatch/assets/` |

## 使用方式

- **编码前：必读 `全局约束.md`，编码过程中作为第一要求**
- 了解整体结构：读 `全局架构.md`
- 修改某个模块：先读 `doc/模块/<模块名>/` 下的《需求文档》与《技术文档》，再动代码
- 新增模块：在 `doc/模块/` 下新建模块目录，补充需求与技术文档，并在 `CLAUDE.md` 的文档目录表中登记
