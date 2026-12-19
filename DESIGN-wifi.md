# 设计：Settings → Wi-Fi（SoftAP 配网 + NTP 对时）

2026-12-19，会话内与用户确认方向后成文。计划文件位置说明：本仓库 `doc/` 是知识库骨架
（结构固定），`docs/` 与其在 Windows 上大小写冲突，故设计文档放仓库根目录。

## 意图与缘起

板上没有 RTC 芯片，开机时间随机（`random_clock()`），电池历史因此记的是假时间
（battery.h 注释明确「时钟从网络对上之前不记」——但 `halo_clock_valid()` 现恒 true，此逻辑从未激活）。
用户要求在 Settings 加 Wi-Fi 页连接网络；连接的既定收益（doc/模块/表盘 待办栏）是 NTP 对时。
电源模块已为此预留 `halo_stay_awake()` 计数器（halo_power.cpp 注释：Wi-Fi、声音）。

## 目标

1. Settings 新分区 **Wi-Fi**（SE_ROWS 加一行，屏模式照 display.h / battery.h）
2. **SoftAP 手机配网**：手表开热点 "HaloWatch-XXXX"（XXXX=MAC 尾 4 hex），captive portal
   （DNS 劫持，手机连上自动弹页），页上选网（AP 端扫描结果下拉）、输密码、选时区，提交
3. 凭证 NVS 持久（namespace `halowatch`，沿用约束——keys `ssid`/`pass`/`tz`），开机有凭证则静默连
4. **NTP 对时**：SNTP + TZ（门户页时区，默认 Asia/Shanghai）；同步回调置标志，
   `halo_clock_valid()` 改读该标志——表盘、日期、电池历史全盘变真
5. **对时成功自动断开 Wi-Fi** 并释放 `halo_stay_awake`（AOD 整夜耗电红线：调制解调器 mA 级 vs 睡时 µA 级）
6. Wi-Fi 活动（配网/连接中/连接态）全程 `halo_stay_awake(true)`，成对释放
7. 屏上状态：未配置 / 正在配网（热点名+引导语）/ 连接中 / 已连（SSID+IP）/ 已对时（时间戳）/
   失败（"Wrong password?"）；操作：Add network（无凭证）或 Replace network、Connect now、Forget

## Builder 审查决议（2026-12-19，opus 独立审查后）

1. **连上但对不了时**（网络屏蔽 UDP 123 / 无外网）：WF_ON 下 **60 s 对时超时** → 自动断开 +
   状态行 "No time from this network"（与密码错误区分）；凭证保留，重启或手动可重试。
   【自决：设计自身省电红线的必然补全】
2. **门户提交后热点不关**：AP+STA 并存直至出结果——手机留在门户页，失败一键重试；
   成功先应答 "Time synced" 页、延迟约 1 s 再整体断开（AP 随 STA 信道跳变致手机瞬断，
   静态页无碍）。【自决：标准 ESP 配网惯例，重试体验优先】
3. **配网期间屏幕保持点亮**（用户正看着手表抄热点名；经 power.h 活动时间戳保亮，
   5 分钟配网超时兜底）。【自决】
4. **离线重启回退到上次对时**：对时成功时把 epoch 写 NVS（key `syn`，仅对时成功时写，
   频率极低）；开机无网且存在 `syn` → 从该时刻继续走，`clock_valid` 仍为 false
   （表盘接近真实、电池历史照旧不记未验证时间），下次同步自动校正；
   完全无 `syn` 才 random_clock。【用户定】

## 非目标 / 反目标

- 不做真实天气（下一版再说）
- 不做周期自动重连校时（待办：每 N 小时静默连-对-断）
- 不做 BLE 配网 / ESP 官方 Provisioning app
- 不做多网络管理列表（v1 单凭证，重配即覆盖；Forget 清空）
- 门户页不做中文（界面文案惯例为英语）
- 失败即崩溃/阻塞帧任务 = 反目标（一切网络调用异步或仅 loop 任务）

## 约束

- 只用 arduino-esp32 核心自带库：`WiFi`（WiFiAP/WiFiSTA/scan 异步）、`WebServer`、`DNSServer`——不引第三方
- **帧任务不阻塞**：`WebServer.handleClient()`、DNSServer、异步扫描推进全部只在 `loop()`
  （与 settings_save_poll / battery_poll 同款纪律）；STA 事件用 `WiFi.onEvent` 回调置 volatile 标志
- 内存：WiFi 栈 + WebServer + DNS 约 50–60 KB 堆（启动日志 free internal 166 KB）；断开后释放
- 图标 0xf1eb（fa-wifi）不在 ic24 集（现集 f054 f0f3 f001 f185 f013 f042 f240 f0e7 f028 f004 f067 f068）——
  补 `assets/halo.conf` 重跑 `tools/halo_assets.py`，生成物入库（资产工具链三处同步规则此处不涉及，
  仅加码点不改比例）
- NVS 沿用 namespace `halowatch`（全局约束第 5 类目下的既定约定），不另开命名空间
- 对时瞬间时钟跳变：表盘/日期会大幅滚动一次——可接受（本身是展示效果）；不视为缺陷
- 配网模式超时：开 AP 后 5 分钟无提交自动退出（省电），屏状态同步

## 方案（已选与弃选）

**配网输入**：①SoftAP+captive portal（选定——无键盘设备的业界标准，手机零安装、连热点即弹页）
vs ②屏选网+USB 串口输密码（最贴合固件命令哲学、实现最小，但离开电脑即不可用）
vs ③屏上迷你键盘（圆屏 466px 工程量最大、体验存疑，Wear OS 真机也不做）。

**Wi-Fi 生命周期**：①对时成功即自动断（选定——表的主场景是 AOD 整夜，Wi-Fi 常开耗电不可接受；
重连 = 开机自动 / 进屏手动）vs ②常开待后续功能（否决：无消费者且耗电）。

**门户触达**：DNS 劫持 captive portal（选定，手机连 AP 自动弹浏览器，免去输 IP）
vs 手动访问网关 IP（弃：手机上输 IP 体验差）。

## 实现决定（HOW 的既定部分）

- 新文件 `HaloWatch/wifi.h`：状态机 `WF_OFF / WF_PROV / WF_CONNECTING / WF_ON / WF_FAIL`、
  NVS 读写、事件回调、SNTP 同步回调、配网 HTTP 服务（PROGMEM 单页 + 提交应答页）、Wi-Fi 屏
  （enter/update/layout/draw + `WIFI_SCREEN` 常量，home 手势照 Settings 分区惯例 HALO_HOME_BOTH）
- `.ino` 接线：include 链在 settings.h 之前插 wifi.h（settings 引用 WIFI_SCREEN）；
  update() 在 display_tick 之后加 `wifi_tick(dt)`（消费 volatile 标志、推状态动画）；
  loop() 加 `wifi_loop()`（handleClient/DNS/异步扫描收割）；SE_ROWS 加第三行（Display、Battery 之后）
- `halo_clock_valid()` 改为 `wifi_time_ok()`（SNTP 置位的 volatile bool）
- 开机流程：setup 读凭证 → 有则 `WiFi.begin` 静默连（不进配网）；连上→SNTP→同步→自动断
- 门户页字段：SSID 下拉（扫描结果 + 手输框兜底）、密码框、时区下拉（UTC / Asia/Shanghai /
  Europe/Moscow / America/New_York，默认 Asia/Shanghai）、提交；应答页 "Saved — the watch is connecting"
- 连接失败（15 s 超时或密码错）：PROV 模式门户保持可重交；直连模式屏状态行显示失败、可手动重试
- 电源交互：进 WF_PROV/CONNECTING/ON 即 `halo_stay_awake(true)`；离开（含自动断、超时退）成对 false

## 留给实现者

- 门户 HTML 排版与样式（单页、深色、手机竖屏优先，≤2 KB）
- Wi-Fi 屏具体坐标与构图（照 battery.h 版式惯例：图标圆盘 + 状态行 + 详情 + 操作行）
- 扫描刷新节奏、重试次数、各超时具体值
- 热点名后缀取 MAC 哪几位
- 测试方式沿本项目惯例：编译 + 上板（`wifi`、`net scan`、`net status` 等串口命令辅助验证）

## 验收（用户视角）

1. Settings 出现 Wi-Fi 分区；无凭证时进屏可 "Add network"，屏显热点名，手机连上自动弹门户
2. 门户选家里网络输密码提交 → 手表数秒内已连、随后时间跳到真实时间（表盘大幅滚动一次）
3. 重启手表 → 自动连、再对时、再自动断；AOD 整夜续航不受影响
4. 密码错 → 屏显失败，门户可重交；配网放着不操作 5 分钟自动退出
5. Forget 后回到未配置状态；`batdemo` 之外的电池历史开始按真实时间记录
6. 路由器不在家时重启 → 表盘显示上次对时的时间并继续走（略慢于真实，下次连上校正）
7. 连上但 60 s 对不上时 → 自动断开、屏显 "No time from this network"，不整夜耗电
