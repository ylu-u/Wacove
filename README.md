# Wacove (v1.2.0)

Windows 11 原生复刻 macOS 灵动刘海桌面交互应用，基于 **C++20 + Win32 + Direct2D 1.1（软件光栅）+ 分层窗口（`UpdateLayeredWindow`）+ DirectWrite + C++/WinRT** 构建，以**极致稳定、超低内存占用、零空闲 CPU、苹果 G2 连续圆角与 SwiftUI 物理弹簧美学**为核心设计标准。

## 核心特性

- **1:1 Apple 工业设计美学**：
  - 底部外凸、顶部内凹耳朵及最大化贴边液滴统一采用苹果 `CALayerCornerCurve.continuous` **G2 曲率连续曲线**，全状态无缝融合；
  - SwiftUI 二阶物理弹簧（`1/240s` 子步）、拉弓防误触唤醒、全屏自动液态融出避让；
  - 专辑封面全色域智能取色（支持纯黑/黑白单色封面补全）流光氛围底光。
- **音乐播放与实时卡拉 OK 歌词**：
  - 通过 Windows GSMTC 接入网易云音乐、QQ音乐、Spotify 及系统播放器，支持黑白名单筛选与 AirPlay 音频输出切换；
  - 酷狗 / 网易云 / QQ 多源在线歌词（零本地磁盘缓存），展开态对标 Apple Music 扩散晕染模糊与中央锁定滚动，收起态随歌词长度灵动伸缩。
- **系统通知 & 音量/亮度 iOS 灵动同步**：
  - 原生 Windows WPN 通知数据库只读监听 + 微信/QQ 窗口闪烁兜底，纯内存高清应用图标提取、连续消息聚合（`×2/×3`）、淡出后内存零残留；
  - Core Audio 音量与 WMI 亮度实时同步，1:1 SF Symbols 静音图标、支持点击静音、拖拽滑条与滚轮调节。
- **四页灵动空间 + 独立 macOS 设置窗口**：
  - 第 1 页：媒体控制与卡拉 OK 歌词 / 无播放态 2×2 设备电量环；
  - 第 2 页：时钟 + 实时天气 + 5 日预报 + 嵌入式 iOS 月历 + 联动日程（含农历与节假日）；
  - 第 3 页：iOS 提醒事项；
  - 第 4 页：**文件抽屉（中转站）**（统一方向 3D 斜叠分组、弹性悬停弹出、跨完整性级别接收资源管理器/浏览器/微信拖入的文件、图片与选区文本）+ **叠放剪贴板**（实时内存同步、原地浮起/落地固定物理与大头针动画、2/3 露字叠放）；
  - 托盘右键打开独立 macOS 风格圆角设置窗口（通用 / 媒体 / 外观 / 天气 / 日程 / 抽屉 / 关于，支持浅色/深色/跟随系统、苹方字体下载安装与液态胶囊开关）。
- **极致轻量化与 Kernel Band 2 最高置顶**：
  - 静态 CRT（`/MT`）零外部 DLL 依赖；
  - 主进程 `Wacove.exe` 运行于 Windows **Kernel Band 2（`uiAccess=true` / `ZBID_UIACCESS`）**，从内核层永久位于 `MyFinderApp` 与普通置顶窗口之上；伴随进程 `WacoveDropHelper.exe` 运行于 `Medium IL (0x2000)`，无感打通跨完整性 OLE 拖放接收（平时 `SW_HIDE` 零占用）。

## 日常开发与一键热更新（本机）

源码保留在仓库目录即可，平时修改代码后双击根目录 [install-band2.bat](file:///a:/yland/install-band2.bat) 或运行：

```powershell
powershell -ExecutionPolicy Bypass -File tools\enable-uiaccess.ps1
```

自动完成：增量编译（Band 2 + `WacoveDropHelper`）→ SHA256 签名 → 停止旧进程 → 覆盖 `C:\Program Files\Wacove\` → 拉起新版，个人配置完整保留。

仅做开发版编译（Band 1，不覆盖系统目录）：

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1 -Clean
```

## 一键构建独立安装包（Inno Setup 6 / 7）

双击 [build-installer.bat](file:///a:/yland/build-installer.bat) 或运行：

```powershell
powershell -ExecutionPolicy Bypass -File tools\build-installer.ps1
```

自动编译 `Wacove.exe` 与 `WacoveDropHelper.exe`、签名并仅导出公钥 `.cer`、打包 `dist\Wacove-Setup-<版本>.exe` 并签名。

## 数据路径与调试参数

- 配置文件：`%APPDATA%\Wacove\config.ini`
- 提醒事项：`%APPDATA%\Wacove\reminders.json`
- 文件抽屉：`%APPDATA%\Wacove\Drawer`（可在设置 → 抽屉中自定义）
- 剪贴板固定：`%APPDATA%\Wacove\ClipboardPins`（可在设置 → 抽屉中自定义；实时剪贴板仅存内存）
- 运行日志：`%LOCALAPPDATA%\Wacove\wacove.log`（超过 1 MB 自动轮转）
- 常用参数：`--mock-media`、`--mock-mono`、`--state collapsed|hover|expanded`、`--page 0..3`、`--stress <秒>`、`--verbose`
