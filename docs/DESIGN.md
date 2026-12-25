# YLand 设计规范与迭代路线图

## 1. 架构概览

YLand 采用单进程原生 C++20 架构，将 UI 渲染与系统异步服务严格隔离：

```
UI 线程 (Win32 + Direct2D 1.1 软件光栅 + UpdateLayeredWindow + DirectWrite)
├── NotchWindow       单顶层分层窗口 (WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)
│                     逐像素透明天然点击穿透 + PerMonitorV2 DPI 适配
├── Renderer          32bpp 预乘透明 DIB Section + ID2D1DCRenderTarget (SOFTWARE)
│                     UpdateLayeredWindow(ULW_ALPHA) 提交 + DwmFlush 节拍同步
├── Animator / Spring 1/240s 固定子步长半隐式欧拉物理弹簧系统
├── ZOrderGuard       WinEventHook + 令牌桶限流/指数退避 + 全屏自动隐藏
├── TrayIcon          独立隐藏普通窗口承接托盘回调与弹出菜单
└── UI Pages          PageIndicator (底部浮点缩放渐变) / MediaPage / ClockPage / PlaceholderPages / CollapsedActivity

后台工作线程
└── MediaService      C++/WinRT GSMTC (MTA) + 50ms 事件去抖 + WIC 封面缩放与 HSL 主色提取
```

## 2. 渲染后端选型说明：为什么采用 Direct2D 软件光栅而非 GPU

第一阶段早期曾实现 **D3D11 + DXGI + DirectComposition** 硬件渲染方案，但在双显卡笔记本（Intel UHD + NVIDIA RTX 4060）实测中发现了显著的内存膨胀问题：

- 即使显式通过 `IDXGIFactory6::EnumAdapterByGpuPreference(MINIMUM_POWER)` 将 D3D11 设备建在 Intel 核显上，NVIDIA Optimus 驱动层仍会将 `nvgpucomp64.dll`、`nvwgf2umx.dll` 与 Intel `igc64.dll` 等模块注入进程地址空间；
- 这导致常驻私有内存高达 **108 MB**（任务管理器专用工作集 **40.8 MB**），且存在触发独立显卡唤醒的风险。

切换为 **Direct2D 软件光栅（`ID2D1DCRenderTarget` + 32bpp DIB）+ 分层窗口 `UpdateLayeredWindow`** 后：
- 完全不加载任何硬件显卡驱动（无 `nv*`、`igd*`、`igc64`），绝不唤醒独显，也不存在 GPU 设备丢失（Device Lost）；
- 静置 20s 私有内存从 **108 MB 降至 6.93 MB**（下降 93.6%），30s 自动工作集修剪后任务管理器专用工作集仅 **0.73 MB**；
- 稳态单帧渲染耗时 **1.2–2.8 ms**，配合 `DwmFlush()` 流畅跑满屏幕刷新率；
- `WS_EX_LAYERED` + `ULW_ALPHA` 在 `alpha = 0` 处天然实现逐像素精确点击穿透，无需额外维护窗口裁剪区域。

## 3. 视觉与动效设计规范

### 3.1 刘海几何与比例（逻辑像素 DIP）

| 状态 | 宽 (W) | 高 (H) | 底角半径 (rb) | 顶耳半径 (re) |
|---|---:|---:|---:|---:|
| 收起 (Collapsed) | 200 | 自动对齐顶部栏（默认 32） | 10 | 6 |
| 悬停 (Hover) | 基础宽 + 18 | 顶部栏高 + 4 | 12 | 6 |
| 收起实时活动 (Activity) | 290 | 自动对齐顶部栏 | 10 | 6 |
| 展开 (Expanded) | 580 | 196 | 30 | 12 |

- 轮廓由两段顶部内凹顺时针圆弧（耳朵）与两段底部外凸逆时针圆弧组成，保证与屏幕顶边零缝隙贴合。
- 底部光晕仅在**媒体页且存在非灰度歌曲封面**（加权平均色 HSL 饱和度 ≥ 0.12）时，从封面自动提取主色生成（`40% -> 100%` 线性渐变，最大透明度 `0.38`）；无播放、黑白/灰度封面或切换至时钟/中转站/便签页时默认为纯黑 `#000000`，并在换曲、换页、停止播放时通过独立弹簧通道平滑过渡或淡出，不留残影。

### 3.2 弹簧曲线参数

| 通道 | Response | Damping | 行为特征 |
|---|---:|---:|---|
| 展开宽度 `shapeW` | 0.42 | 0.72 | 约 4% 微过冲，灵动弹跳 |
| 展开高度 `shapeH` | 0.48 | 0.74 | 略滞后于宽度，形成果冻感 |
| 收起 `shapeW/H` | 0.38 | 0.90 | 利落收束无明显回弹 |
| 悬停 `hover` | 0.30 | 0.60 | 轻快微弹反馈 |
| 内容显隐 `contentAlpha` | 0.25 / 0.15 | 1.0 | 展开宽度达 60% 后淡入；收起立即淡出 |
| 切页偏移 `pageOffset` | 0.35 | 0.86 | 平滑无抖动横向滑动 |

### 3.3 性能与内存护栏

- **按需渲染**：动画静止且无内容脏标记时，主循环阻塞于 `MsgWaitForMultipleObjectsEx(0, ...)`，不触发任何绘制，空闲 CPU 占用 **0%**。
- **低内存目标**：静置私有内存约 **6.9 MB**，静置 30 秒后调用 `SetProcessWorkingSetSizeEx(-1, -1)` 修剪一次工作集。
- **后续微优化方向**：收起态 24fps 实时活动频谱当前每帧提交完整画布，10 秒 CPU 累计约 `0.86s`，后续可改用 `UpdateLayeredWindowIndirect` 仅提交频谱脏矩形进一步降低动态功耗。

## 4. 分阶段演进路线图

### 第一阶段（已完成）：基础壳子、动效、置顶守护与媒体播控
- Direct2D 软件光栅 + `UpdateLayeredWindow` 透明渲染管线与 PerMonitorV2 DPI 支持
- SwiftUI 风格弹簧动画、收起/悬停/展开状态机、逐像素点击穿透
- 置顶防抢层守护、全屏隐藏与可选 UIAccess 签名脚本
- GSMTC 实时媒体同步、封面与主色提取、收起态频谱动画
- 媒体页、时钟与迷你月历页、中转站与便签占位页

### 第二阶段：在线歌词获取与实时滚动
- **数据源策略**：
  - 主源：LRCLIB 公共接口（`https://lrclib.net/api/get?track_name=&artist_name=&duration=`），支持精准时间轴 LRC 匹配。
  - 备选源：网易云音乐公开搜索与歌词接口，用于补充华语曲库与翻译歌词。
  - 本地缓存：`%LOCALAPPDATA%\YLand\lyrics_cache\` 按曲名+歌手哈希缓存，减少重复请求。
- **界面呈现**：
  - 收起态中段替换或轮播当前歌词行（参考 macOS 灵动歌词胶囊样式），支持超长平滑滚动与淡入淡出。
  - 展开态媒体页右栏升级为双行高亮歌词视图（当前句高亮加粗、下一句弱化预览，支持中英双语副行）。

### 第三阶段：Windows 系统通知同步（微信、QQ 等）
- 接入 `Windows.UI.Notifications.Management.UserNotificationListener` 监听系统 Toast 通知。
- **关键前提**：Windows 要求调用 `UserNotificationListener` 的桌面应用具备 **Package Identity（包标识）**，因此第三阶段需提供 **Sparse Package（稀疏包）** 或 **MSIX** 打包方案，并引导用户在系统隐私设置中授予通知访问权限。
- 通知到达时刘海自动以灵动弹跳临时展开预览条（应用图标、发送者、消息摘要），支持悬停停留、点击跳转原应用或一键忽略。

### 第四阶段：文件中转站、快速便签与多显示器
- **文件中转站（页 2）**：实现 `IDropTarget` 接收拖拽文件/图片/文本，支持预览缩略图、拖出到其他应用（`DoDragDrop`）、一键复制路径与清空暂存区。
- **快速便签（页 3）**：轻量本地持久化便签（Markdown/纯文本），支持勾选待办与快捷键快速唤出。
- **多显示器支持**：允许用户配置刘海跟随主屏、指定显示器或跟随鼠标所在屏幕，自动响应热插拔与不同显示器独立 DPI。
