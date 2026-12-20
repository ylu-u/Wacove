[README.md](https://github.com/user-attachments/files/36613377/README.md)
# Wacove (v1.1.2)

<p align="center">
  <img src="./main/icon.png" width="96" height="96" alt="Wacove Logo" />
</p>
<h1 align="center">Wacove</h1>
Windows 11 原生复刻 macOS 灵动刘海桌面交互应用，基于 **C++20 + Win32 + Direct2D 1.1（软件光栅）+ 分层窗口（`UpdateLayeredWindow`）+ DirectWrite + C++/WinRT** 构建，以**极致稳定、超低内存占用、零空闲 CPU、苹果 G2 连续圆角与 SwiftUI 物理弹簧美学**为核心设计标准。

## 核心特性

- **1:1 Apple 工业设计美学**：
  - 底部外凸与顶部内凹耳朵均采用苹果 `CALayerCornerCurve.continuous` **G2 曲率连续曲线**，全状态同心圆角，与屏幕上沿零断层融合；
  - SwiftUI 物理弹簧曲线（`1/240s` 半隐式欧拉子步），全屏自动液态融出避让；
  - 专辑封面全色域智能取色（支持纯黑/黑白单色封面补全）流光氛围底光。
- **音乐播放与实时卡拉 OK 歌词**：
  - 通过 Windows GSMTC 接入网易云音乐、QQ音乐、Spotify 及系统播放器；
  - 酷狗 KRC 逐字歌词在线获取（零本地磁盘缓存），展开态对标 Apple Music 扩散晕染模糊与中央锁定滚动，收起态随歌词长度灵动伸缩。
- **系统通知 & 音量/亮度 iOS 灵动同步**：
  - 原生 Windows WPN 通知数据库只读监听 + 微信/QQ 窗口闪烁兜底，纯内存高清应用图标提取、连续消息聚合（`×2/×3`）、悬停超长文本平滑跑马灯、淡出后内存零残留；
  - Core Audio 音量与 WMI 亮度实时同步，1:1 SF Symbols 布尔挖空静音图标、支持点击静音、拖拽滑条与滚轮调节。
- **五页灵动空间**：媒体与歌词 / 时钟 + 实时天气 + 5日预报 + 嵌入式 iOS 月历 + 联动日程 / 文件中转站 / iOS 提醒事项 / 苹方字重字号与开关设置页。
- **极致轻量化与 Kernel Band 2 最高置顶**：
  - 静态 CRT（`/MT`）单文件零外部 DLL 依赖，静置私有内存约 **10–12 MB**、空闲 CPU **0%**；
  - 支持 Windows **Kernel Band 2（`uiAccess=true` / `ZBID_UIACCESS`）**，从内核层永久位于 `MyFinderApp` 与所有普通置顶窗口之上，零抢焦点、零闪烁。

## 日常开发与一键热更新（本机）

源码保留在仓库目录即可，平时修改代码后无需打安装包，双击根目录 [install-band2.bat](file:///a:/yland/install-band2.bat) 或运行：

```powershell
powershell -ExecutionPolicy Bypass -File tools\enable-uiaccess.ps1
```

约 12 秒自动完成：全量编译（Band 2）→ SHA256 + 时间戳签名 → 停止旧进程 → 覆盖 `C:\Program Files\Wacove\Wacove.exe` → 拉起新版，个人配置完整保留。

仅做开发版编译（Band 1，不覆盖系统目录）：

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1 -Clean
```

## 一键构建独立安装包（Inno Setup 6 / 7）

需已安装 Inno Setup 6 或 7（脚本自动定位 `ISCC.exe`）。双击 [build-installer.bat](file:///a:/yland/build-installer.bat) 或运行：

```powershell
powershell -ExecutionPolicy Bypass -File tools\build-installer.ps1
```

自动完成：
1. 读取 [CMakeLists.txt](file:///a:/yland/CMakeLists.txt) 版本号并编译 Band 2 Release 程序；
2. 用本地代码签名证书（SHA256 + RFC3161 时间戳）签名 `Wacove.exe`，仅导出**公钥 `.cer`**（绝不打包私钥）；
3. 调用 Inno Setup 编译 [installer/Wacove.iss](file:///a:/yland/installer/Wacove.iss) 生成 `dist\Wacove-Setup-<版本>.exe` 并签名。

安装包特性：
- 固定安装至 `C:\Program Files\Wacove`（满足 Windows 内核 Band 2 安全目录白名单，体积约 1 MB）；
- 自动信任公钥证书、可选创建桌面快捷方式与开机自启、安装完毕以普通用户令牌拉起即享 **Band 2**；
- 相同 `AppId` 原地覆盖升级：自动停止旧版、替换程序并保留 `%APPDATA%\Wacove\config.ini` 与 `reminders.json` 全部数据。

## 数据路径与调试参数

- 配置文件：`%APPDATA%\Wacove\config.ini`（首次启动自动从旧版 `%APPDATA%\YLand\` 无损迁移）
- 提醒事项：`%APPDATA%\Wacove\reminders.json`
- 运行日志：`%LOCALAPPDATA%\Wacove\wacove.log`（超过 1 MB 自动轮转）
- 崩溃转储：`%LOCALAPPDATA%\Wacove\crash\wacove_*.dmp`
- 常用参数：`--mock-media`、`--mock-mono`、`--state collapsed|hover|expanded`、`--page 0..4`、`--stress <秒>`、`--verbose`
- 置顶诊断：`powershell -ExecutionPolicy Bypass -File tools\zorder.ps1`
