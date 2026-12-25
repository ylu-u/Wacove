<p align="center">
  <img src="res/icon.png" width="128" height="128" alt="Wacove" />
</p>

<h1 align="center">Wacove</h1>

<p align="center">
  <b>轻量极简的 Windows 灵动刘海</b><br/>
  把 macOS / iPhone 的灵动岛体验带到你的 Windows 桌面
</p>

<p align="center">
  <a href="https://github.com/ylu-u/Wacove/releases/latest"><img src="https://img.shields.io/github/v/release/ylu-u/Wacove?style=flat-square&label=%E6%9C%80%E6%96%B0%E7%89%88%E6%9C%AC&color=black" alt="最新版本" /></a>
  <a href="https://github.com/ylu-u/Wacove/releases"><img src="https://img.shields.io/github/downloads/ylu-u/Wacove/total?style=flat-square&label=%E4%B8%8B%E8%BD%BD&color=black" alt="下载量" /></a>
  <img src="https://img.shields.io/badge/Windows-10%20%7C%2011%20x64-black?style=flat-square&logo=windows" alt="Windows 10 | 11 x64" />
  <img src="https://img.shields.io/badge/%E5%AE%89%E8%A3%85%E4%BD%93%E7%A7%AF-~3%20MB-black?style=flat-square" alt="安装包约 3 MB" />
</p>

<p align="center">
  <a href="https://github.com/ylu-u/Wacove/releases/latest"><b>⬇ 下载最新版</b></a>
</p>

---

## ✨ 它能做什么

Wacove 常驻在屏幕顶部正中，平时只是一枚安静的黑色小刘海；鼠标移上去会轻轻弹起，点击即可展开成一块「灵动空间」。音乐、歌词、通知、音量、天气、日程、待办和临时文件，都能在这里一眼看到、随手处理。

### 🎵 音乐与逐字歌词

- 自动识别 **网易云音乐、QQ 音乐、Spotify** 以及系统自带播放器，播放 / 暂停 / 切歌 / 拖动进度一应俱全
- 酷狗 / 网易云 / QQ 多源在线歌词，**卡拉 OK 逐字高亮**，展开后是 Apple Music 风格的模糊滚动歌词，收起时歌词在刘海里随长度灵动伸缩
- 根据专辑封面自动取色，刘海下方泛起柔和的氛围光
- 一键切换音频输出设备（耳机 / 音箱 / 蓝牙），可设置播放器黑白名单，只显示你想看的播放器

### 🔔 通知、音量与亮度

- 微信、QQ 等应用的新消息会从刘海里「冒」出来，连续消息自动合并为 `×2 / ×3`
- 调节音量或屏幕亮度时，刘海变身 iOS 风格的指示条：可拖动、可滚轮微调，点一下图标即可静音

### 🗓 时钟、天气与日程

- 大号时钟 + 实时天气 + 未来 5 日预报（默认按 IP 自动定位，也可手动指定城市）
- 内嵌月历，显示 **农历与法定节假日**，并与日程联动

### ✅ 提醒事项

- iOS 风格待办清单，支持「今天 / 明天 / 后天」快捷设期

### 📂 文件抽屉 & 叠放剪贴板 <sup>1.2.0 新增</sup>

- 把文件、图片或选中的文字从 **资源管理器、浏览器、微信** 拖到刘海上，就能暂存在抽屉里，需要时再拖出来用 —— 跨窗口搬运文件不再来回切换
- 剪贴板内容实时叠放展示，常用内容可以「钉住」长期保留

### ⚙️ 独立设置窗口 <sup>1.2.0 新增</sup>

- 在任务栏托盘图标上右键即可打开 macOS 风格的设置窗口：通用 / 媒体 / 外观 / 天气 / 日程 / 抽屉 / 关于
- 支持浅色 / 深色 / 跟随系统，可一键下载安装苹方字体，自由调整字重与字号

### 🪶 轻巧、安静、不打扰

- 单文件原生程序，无需安装任何运行库；空闲时 CPU 占用为 **0%**，内存仅十几 MB
- 进入全屏游戏或视频时自动隐藏，退出后自动回来
- 运行在系统最高置顶层，不会被其它置顶窗口遮挡，也不会抢走你的输入焦点
- 兼容 MyFinder 等顶部栏工具，自动对齐高度

---

## 📥 安装

1. 前往 [Releases](https://github.com/ylu-u/Wacove/releases/latest) 下载 `Wacove-Setup-<版本号>.exe`
2. 双击运行，按向导完成安装（可勾选「创建桌面快捷方式」与「开机自动启动」）
3. 安装完成后 Wacove 会自动启动，屏幕顶部正中出现刘海即表示运行成功

> [!NOTE]
> 为了让刘海始终显示在最上层，安装程序会固定安装到 `C:\Program Files\Wacove`，并在本机信任 Wacove 自带的签名证书。这是 Windows 对「系统最高置顶层」程序的硬性要求，因此安装时需要管理员权限。

**升级**：直接运行新版安装包覆盖安装即可，所有设置、提醒事项和抽屉文件都会保留。

**卸载**：在「设置 → 应用 → 已安装的应用」中找到 Wacove 卸载，卸载时可选择是否同时清除个人数据。

---

## 🖱 使用方法

| 操作 | 效果 |
|---|---|
| 鼠标移到刘海上 | 刘海轻微弹起（悬停片刻可自动展开，可在设置中关闭） |
| 单击刘海 | 展开灵动空间 |
| 横向滚轮 / `Shift` + 滚轮 / 在底部圆点处滚动 | 在四个页面之间切换 |
| 鼠标移开 | 自动收起 |
| 拖动文件 / 图片 / 文字到刘海 | 存入文件抽屉 |
| 右键通知或音量 / 亮度条 | 立即关闭 |
| 窗口最大化时 | 刘海自动收成贴边小液滴，鼠标移到屏幕顶部正中或点击即可唤醒 |
| 托盘图标右键 | 打开设置、开机自启、退出 |

四个页面依次为：**音乐与歌词** → **时钟 · 天气 · 日程** → **提醒事项** → **文件抽屉与剪贴板**。

---

## ❓ 常见问题

<details>
<summary><b>下载或运行安装包时，Windows 提示「已保护你的电脑」怎么办？</b></summary>

Wacove 是个人开发的开源软件，没有购买商业代码签名证书，所以 SmartScreen 会弹出提示。点击 **更多信息 → 仍要运行** 即可。
</details>

<details>
<summary><b>刘海没有显示歌词 / 没有识别到播放器？</b></summary>

请确认播放器已开启 Windows 系统媒体控制（按键盘音量键时能看到系统媒体浮窗即可）。部分冷门歌曲可能暂无在线歌词。另外检查一下「设置 → 媒体」中是否把该播放器加入了黑名单。
</details>

<details>
<summary><b>天气显示的城市不对？</b></summary>

默认按网络 IP 自动定位，使用代理或 VPN 时可能不准，可在「设置 → 天气」中手动指定城市。
</details>

<details>
<summary><b>我的数据存放在哪里？</b></summary>

所有数据都只保存在本机，不会上传：

- 设置：`%APPDATA%\Wacove\config.ini`
- 提醒事项：`%APPDATA%\Wacove\reminders.json`
- 文件抽屉：`%APPDATA%\Wacove\Drawer`（可在设置中更改）
- 钉住的剪贴板：`%APPDATA%\Wacove\ClipboardPins`（可在设置中更改；未钉住的剪贴板内容只存在内存中）
- 运行日志：`%LOCALAPPDATA%\Wacove\wacove.log`
</details>

<details>
<summary><b>遇到问题怎么反馈？</b></summary>

欢迎在 [Issues](https://github.com/ylu-u/Wacove/issues) 中提交，附上系统版本和 `%LOCALAPPDATA%\Wacove\wacove.log` 日志文件能帮助更快定位问题。
</details>

---

<p align="center">
  如果你喜欢 Wacove，欢迎点一个 ⭐ Star 支持一下！
</p>
