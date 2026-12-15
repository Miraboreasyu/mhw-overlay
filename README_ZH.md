# MHW Overlay (`mhw_overlay.dll`) — v1.0.0

[English](README.md) | **简体中文**

适用于 **《怪物猎人：世界 — 冰原》**（Steam 15.23 / Build `15539686`）的统一纯 2D 叠加层中间件。

`mhw_overlay.dll` 为多个原生 C/C++ 插件提供统一的渲染、字体、输入与配置宿主，使各插件无需重复 Hook DirectX / ImGui、不破坏 DX12 或 4K HDR、也不劫持游戏鼠标，即可注册统一面板分页与常驻 2D HUD 图层。

---

## 核心特性

- **贴边抽屉面板 + 双栏导航 + 置顶只读 HUD + 独立 2D 图层**：
  - 统一贴边抽屉（`Left` 左侧 / `Right` 右侧 / `Bottom` 底部，默认左侧 38% 宽度），由 `Sidebar` 左侧分页栏与可滚动 `Content` 内容区两个平级窗格组成（透明 `ChildBg` 减少 4K 过度绘制），并内置固定在末尾的 `Overlay` 设置页；首次打开自动选中 `sortOrder` 最小的分页。
  - 显式 **双栏焦点状态机**（`Sidebar` <-> `Content`）：在 `Sidebar` 上下移动即时预览分页内容，金/灰边框高亮当前激活窗格，底部提示栏随焦点模式实时更新。
  - 可选 **置顶只读模式（Pinned Read-Only）**：关闭焦点面板后以较低背景透明度保留活动分页的实时读数，零输入/导航拦截，不影响正常游玩。
  - 非交互 2D `Background` 与 `Hud` 图层桶（支持 `BeginHudWidget` / `EndHudWidget` 直接组合 HUD 控件），按 `(bucket, zOrder, regOrder)` 确定性排序，在 `[Layers]` 段按控件持久化 `<layerId>.visible` / `<layerId>.opacity`，在 `Overlay` 分页提供 `[Hide All HUD]` / `[Show Defaults]` 一键控制，并支持一键纯净截图隐藏。
- **原生 DX11 + DX12 + 零额外 Pass 4K HDR 管线**：
  - **零 `ResizeBuffers` Hook**：DX11 采用每帧瞬态后缓冲 RTV；DX12 采用无 `AddRef` 借用后缓冲、复用游戏 RTV 并镜像 `fullscreenLatch`。
  - **直出后缓冲统一 HDR 像素着色器**：在 DX11 与 DX12 中单 Pass 直接渲染至后缓冲 RTV，原生支持 SDR (`0`)、HDR10 PQ (`1`, BT.2087 + ST.2084) 与 scRGB (`2`)，可调纸白亮度（nits），彻底省去 4K 离屏 RT、830 万像素清屏与全屏合成 Pass。
  - **极低帧开销**：稳态 DX11 `PrepareFrame` 无锁、精简 `D3D11PipelineBackup`（去除 256 槽 `ClassInstance` 栈数组），无顶点绘制时零 GPU 开销提前返回。
  - **内置中文/CJK 字体与分辨率自适应缩放**：Segoe UI 自动合并系统 CJK 字体（`msyh` / `simhei`），按屏幕高度自动缩放。
- **极简双点 Hook 与高兼容性**：
  - 仅通过原子链式 5 字节 `E9` 跳转 Hook `cD3DRender::present`（`RVA 0x023AA290`）与 `sKeyboard::move`（`RVA 0x022E74F0`）。
  - 自研 Win32 / XInput / IME 桥接：不写 `SetPropA("IMGUI_CONTEXT")`（与 SharpPluginLoader 完全兼容）、带 WndProc 成环防护、支持 `WM_KEYDOWN` + `WM_SYSKEYDOWN`（`Alt+键`）全局热键（关闭面板时通过 256-bit 无锁位图阻止 `ConsumeKey` 热键泄漏到 `sKeyboard::move`，面板关闭时延迟吞掉尚未松开的手柄按键释放以防串入游戏，并在空闲切激活时清空陈旧按键队列）、全程使用 CRT 堆（零 `MtAllocator` 占用）。
- **键盘 + 手柄导航 + 面板域安全鼠标滚轮/滚动条/点击交互（零鼠标劫持）**：
  - 原生键盘与 XInput 手柄导航，并在交互面板打开（且游戏未处于文本输入状态）时安全启用**面板域内鼠标滚轮、14 px 滚动条滑块拖拽与左键点击交互**。
  - 永久保持 `ImGuiConfigFlags_NoMouseCursorChange`，绝不触碰 `sAppExt+0x2C26`（`ForceShowCursor`）、`sMouse+0xE0` 或 Win32 光标显隐；未拖拽时自动忽略鼠标视角模式隐藏居中锁定的虚拟坐标。
  - `RenderOverlayHub` 每帧通过 `UpdateInteractivePanelRect()` 发布交互抽屉（及活动弹出菜单）在后缓冲像素空间中的矩形区域：仅当左键点击落在该矩形内时才捕获面板交互，面板外点击以及关闭、置顶只读或纯净截图模式下的所有鼠标事件均原样透传给游戏与其他插件。
  - 四路 `Content` 内容区滚动：鼠标拖拽滚动条滑块（即使当前焦点在 `Sidebar` 也能直接拖拽并切入 `Content`）、鼠标滚轮（悬停内容区由 ImGui 原生处理，光标隐藏或悬停 `Sidebar` 时由零双倍滚动回退路径接管）、手柄右摇杆纵向滚动，以及键盘/十字键 `Up`/`Down`/`PageUp`/`PageDown` 越过末尾只读文本行的边缘滚动。
  - 仍提供只读 `GetMouseState` 接口，方便有需要的下游插件自行实现鼠标交互。
- **纯 C11 ABI v1（`include/mhw_overlay_api.h`，`abiVersion = 1`，`runtimeBuild = 3`）**：
  - 单一 C 导出 `MhwOverlay_GetApi`，基于 `structSize` 的只增不删前/后向兼容设计，标识符避开 Win32 宏冲突，无 `<windows.h>` / DirectX / ImGui 头文件依赖。

---

## 操作说明（双栏焦点状态机）

| 操作 | 键盘 / 鼠标 | 手柄（XInput） |
| :--- | :--- | :--- |
| 打开 / 关闭统一面板 *（自动选中 `sortOrder` 最小分页）* | `F10` *（可配置）* | `LB + Back` *（可配置）* |
| 在 `Sidebar` 预览分页 | `Up` / `Down` | 十字键 / 左摇杆 `上` / `下` |
| 进入当前分页内容区（`Sidebar` -> `Content`） | `Right` / `Enter` / `Space` / 点击分页或 `Content` 区域 | `十字键右` / `A` |
| 在 `Content` 中浏览控件 | 方向键 / `Tab` / 左键点击 | 十字键 / 左摇杆 / `A` |
| 滚动 `Content` 内容区 | 鼠标滚轮 / 拖拽滚动条 / `Up`·`Down`·`PageUp`·`PageDown` 边缘滚动 | 右摇杆 `上` / `下`、十字键边缘滚动 |
| 触发 / 确认控件（`Content` 中） | `Enter` / `Space` / 左键点击 | `A` |
| 返回 `Sidebar`（`Content` 中）/ 关闭面板（`Sidebar` 中） | `Esc` | `B` |
| 跨分页切换并直接进入 `Content` | `Ctrl + Tab` / `Ctrl + Shift + Tab` / 点击 `Sidebar` 分页 | `LB` / `RB` |
| 纯净截图模式（隐藏全部面板与可隐藏图层） | `ScrollLock` *（可配置）* | — |

---

## 安装与配置（`mhw_overlay.ini`）

将发布包解压至游戏根目录（即将 `mhw_overlay.dll` 与可选的 `mhw_overlay.ini` 放入 `<游戏根目录>\nativePC\plugins\`，由 Stracker's Loader 加载）。运行日志输出至 `nativePC\plugins\mhw_overlay.log`。

默认 `mhw_overlay.ini` 配置项说明：

| 配置键 | 类型 / 范围 | 说明 |
| :--- | :--- | :--- |
| `PanelHotkeyVk` / `PanelHotkeyMods` | 键名或十六进制 VK / 修饰位（`1=Ctrl, 2=Shift, 4=Alt`） | 打开/关闭贴边面板的全局快捷键（默认 `0x79` = `F10`）。 |
| `CleanShotHotkeyVk` / `CleanShotHotkeyMods` | 键名或十六进制 VK / 修饰位 | 切换纯净截图模式，隐藏面板、置顶视图及支持隐藏的 2D 图层（默认 `0x91` = `ScrollLock`）。 |
| `GamepadToggleMask` | 十六进制位掩码（`MhwOverlayGamepadBtn`） | 手柄组合键开关面板（默认 `0x120` = `LB + Back`，`0` 为禁用）。 |
| `HdrWhiteNits` | `0.0`（自动）或 `80.0..1000.0` | HDR10 PQ / scRGB 下的 SDR 纸白亮度（自动模式按 `gameWhiteNits * 0.85` 钳位在 `[120, 320]`）。 |
| `UiScale` | `0.00`（自动）或 `0.50..2.50` | 全局 UI 缩放倍率（自动模式按后缓冲高度相对 1080p 计算）。 |
| `GlobalOpacity` | `0.20..1.00` | 作用于带 `kMhwOverlayLayerFlagAllowOpacity` 标志的 2D 图层的全局透明度倍率。 |
| `PanelDockSide` | `0`（左）/ `1`（右）/ `2`（底） | 统一抽屉停靠边缘（默认 `0` = 左侧）。 |
| `PanelWidthPct` | `0.25..0.65` | 抽屉占屏幕宽度（左/右）或高度（底）的比例（默认 `0.38`）。 |
| `PanelBgAlpha` | `0.25..0.95` | 聚焦状态下抽屉背景不透明度（默认 `0.72`；置顶只读模式使用其 `75%`）。 |
| `PanelPinned` | `0` / `1` | 面板关闭焦点时是否保留为非交互只读置顶视图（默认 `0`）。 |

各插件 2D HUD 控件的开关与不透明度自动持久化在 `[Layers]` 段的 `<layerId>.visible=0|1` 与 `<layerId>.opacity=0.10..1.00`（兼容旧版 `[Layer.<id>]` 读取）。可在内置 `Overlay` 分页中逐项调整并保存。

---

## 构建、测试与打包

需要 Visual Studio 2022 MSVC x64 工具链（`cl.exe` / `link.exe`）。

```bat
:: 编译 build\mhw_overlay.dll (C++17, /O2 /MT /W4 /WX)
build.bat

:: 编译并部署到游戏 nativePC\plugins\（若已有 mhw_overlay.ini 则自动保留）
:: 可通过环境变量 MHW_GAME_DIR 指定自定义游戏根目录
build.bat --deploy

:: 运行 3 种严格 C11 ABI 编译测试 + 7 组离线单元测试（test_overlay_offline.cpp）
:: + 6 组无头 Dear ImGui 滚动回归测试（test_overlay_scroll.cpp）
run_tests.bat

:: 生成仅包含游戏运行时文件的发布包 dist\mhw-overlay-v1.0.0-15.23.zip
python tools\package_release.py --version 1.0.0
```

在运行 `run_tests.bat` 前设置环境变量 `MHW_TEXT_BIN` 指向解壳后的 15.23 `text_1523.bin`，可额外启用逐字节 15.23 函数序言与 Hook 冲突离线校验。

`run_tests.bat` 测试覆盖：
- **`test_overlay_abi_c.c`**（3 种 C11 模式）：无 OS 头文件、`<windows.h>` 前引入、`<windows.h>` 后引入（`/TC /std:c11 /W4 /WX`，校验 `abiVersion = 1`、`runtimeBuild = 3`、结构偏移与 Win32 宏安全）。
- **`test_overlay_offline.cpp`**（7 组单元测试）：ABI 校验、分页与图层注册排序、键盘/手柄/外部捕获共存与 `FocusTabContent()`、热键冲突与原子消费、INI 往返持久化、RGBA8 纹理队列与步幅解包、15.23 函数序言与 Hook 零冲突校验。
- **`test_overlay_scroll.cpp`**（6 组无头 Dear ImGui 滚动回归）：鼠标滚动条滑块拖拽（含从 `Sidebar` 焦点发起）、鼠标滚轮与隐藏光标/侧边栏回退零双倍滚动、方向键上下边缘滚动、`PageDown`/`PageUp` 边缘滚动无回弹、手柄右摇杆滚动、以及置顶只读模式滚动锁定。

---

## 插件接入速览

只需将 `include/mhw_overlay_api.h` 复制到插件工程即可，无需链接 `.lib`，也无需引入 DirectX 或 Dear ImGui 头文件。

- 使用 `MhwOverlay_TryAcquire()`（或无 `<windows.h>` 时使用 `MhwOverlay_TryAcquireFromProc(fn)`）获取 `const MhwOverlayApi*`。
- 通过 `api->layers->RegisterTab(...)` 注册统一抽屉分页，通过 `api->layers->RegisterLayer(...)` 注册常驻 2D HUD 图层。
- **ABI v1 增量扩展**：
  - `runtimeBuild = 2`：`MhwOverlayUiApi::BeginHudWidget` / `EndHudWidget` 支持在 2D 图层内直接拼装自适应尺寸、无输入拦截的 HUD 卡片。
  - `runtimeBuild = 3`：`MhwOverlayLayerApi::FocusTabContent()`（调用前用 `MhwOverlay_HasFocusTabContent(api)` 检查）可让插件快捷键打开自身分页并一步将焦点落入 `Content` 内容区。
- 完整 C 代码示例与接口说明请参阅 [README.md](README.md) 及 [include/mhw_overlay_api.h](include/mhw_overlay_api.h)。

---

## 开源许可

本项目基于 [MIT License](LICENSE) 发布；内嵌的 [Dear ImGui](third_party/imgui/LICENSE.txt) 同样采用 MIT 许可。
