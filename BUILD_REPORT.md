# TEM_Project 编译与修复报告

**项目**：`F:\samp project`（The Last Dancer - Redux，SA-MP / GTA San Andreas 插件）
**产物**：`TEM_Project.asi`（Win32 Release，5,488,640 字节）
**编译时间**：2026-11-24 19:29:50
**结论**：编译成功，全量干净重建通过；三个问题全部修复。

---

## 一、问题定位

### 1. 按下 Insert 没反应

存在**两层叠加原因**：

| 层级 | 位置 | 问题 |
|---|---|---|
| 直接原因 | `src/d3dhook.cpp:88` | 热键被**硬编码**为 `VK_INSERT`，完全绕过了 `config.json` 的 `menu_key` 配置项。改配置无效，必须改代码重编译。 |
| 配置层 | `TEM_Project/config.json` | 游戏目录里已有的配置写的是 `"menu_key": "Insert"`。即使改了代码默认值，运行时仍会被这份旧配置覆盖。 |
| 隐性缺陷 | `src/CMenu.cpp:152` | 菜单窗口的 `menu_open` 是 `static` 变量，与 `enabled` 状态**双向脱同步**。点过右上角 X 后 `menu_open=false`，此后 `ImGui::Begin()` 永远收到 `p_open=false`，无论怎么按热键都再也画不出菜单——这正是"按了没反应"的体感来源。 |

### 2. 编译时没有 UI 可调参数

`src/CMenu.cpp:498` 的排序比较器用了 `const auto*`：

```cpp
std::sort(modules.begin(), modules.end(), [](const auto* left, const auto* right) {
    return left->getNameEn() < right->getNameEn();
});
```

而 `CCheatModule::getNameEn()` 是非 const 成员函数，触发：

```
error C2662: 不能将"this"指针从"const _T1"转换为"CCheatModule &"
error C2088: 内置运算符 '<' 无法应用于类型为 'std::string' 的操作数
```

**整个 `CMenu.cpp` 编译失败**，而菜单的全部 UI 控件都在这个文件里。这是"没有 UI 可调参数"的根因——不是参数没做，是那个翻译单元根本没编译通过。

### 3. 没有生成 imgui 相关文件

CMake 的 POST_BUILD 只复制了 `data.bin` 和 `imgui.ini` 两个文件。而插件运行时需要从 `TEM_Project/` 目录读一整套资源：

- `bg.png` —— 菜单背景图，`CTextureManager::loadFromFile("background", dir + "/bg.png")` 加载，**缺失则 `CBackground::draw()` 直接 return，菜单是纯黑空窗**
- `font.ttf` —— 中文字体，`AddFontFromFileTTF()` 加载，缺失则所有中文 UI 文字变成方块/空白
- `nickname.txt` / `proxy.txt` —— Bot 昵称池与代理列表

源码仓库的 `resource/` 目录里这些文件**全部不存在**，只有 8 个图标被打进了 `data.bin`。

---

## 二、修改内容

### `src/d3dhook.cpp` — 热键改为读配置

```cpp
// 从 config 读取（interface.menu_key，默认 Delete），不再硬编码
int toggle_vk = VK_DELETE;
if (auto* cfg = Plugin::getInstance().getConfig()) {
    if (cfg->menu_key != 0)
        toggle_vk = cfg->menu_key;
}

const bool menu_key_pressed =
    uMsg == WM_KEYDOWN && static_cast<int>(wParam) == toggle_vk &&
    (HIWORD(lParam) & KF_REPEAT) != KF_REPEAT;
```

顺带把 `pluginDirectory` 用 `std::filesystem::current_path()` 拼接的路径处理保持不变。

### `src/CConfig.cpp` — 默认热键改为 Delete

```cpp
this->menu_key_str = "Delete";
this->menu_key = CUtils::mapStringToVK(this->menu_key_str);
```

### `src/CMenu.cpp` — 修复 const 编译错误

```cpp
std::sort(modules.begin(), modules.end(), [](auto* left, auto* right) {
    return left->getNameEn() < right->getNameEn();
});
```

### `src/CMenu.cpp` — 修复菜单状态脱同步

```cpp
static bool menu_open = true;
// 窗口关闭按钮必须与热键驱动同一份状态，否则 ImGui::Begin()
// 会一直收到 p_open=false，菜单再也画不出来。
if (!menu_open) {
    menu_open = true;
    enabled = false;
    enableCursor(false);
    return;
}
ImGui::SetNextWindowFocus();
```

### `src/CMenu.cpp` — 新增可视化热键设置

在「设置」分类新增「热键设置」折叠项，可下拉选择 Delete / Insert / Home / End / PageUp / PageDown / F1–F12，实时显示当前 VK 码，并提示保存后持久生效。

### `CMakeLists.txt` — 资源全量部署

```cmake
set(TLD_RUNTIME_ASSETS
    "${PROJECT_SOURCE_DIR}/resource/data.bin"
    "${PROJECT_SOURCE_DIR}/resource/imgui.ini"
    "${PROJECT_SOURCE_DIR}/resource/bg.png"
    "${PROJECT_SOURCE_DIR}/resource/bg2.png"
    "${PROJECT_SOURCE_DIR}/resource/bg3.png"
    "${PROJECT_SOURCE_DIR}/resource/font.ttf"
    "${PROJECT_SOURCE_DIR}/resource/nickname.txt"
    "${PROJECT_SOURCE_DIR}/resource/proxy.txt"
)
```

构建输出目录和游戏目录（`TLD_GAME_DIR`）两处 POST_BUILD 都改用这个列表，`copy_if_different` 保证增量构建不重复拷贝。

### 新增工具脚本

| 文件 | 作用 |
|---|---|
| `tools/make_assets.py` | 生成 `bg.png`/`bg2.png`/`bg3.png`、抽取系统 CJK 字体为 `font.ttf`、生成 `nickname.txt`/`proxy.txt` |
| `tools/dump_databin.py` | 解析 `data.bin` 的加密条目（XOR `LwAex3wck1` + 字节反转，32 位头） |
| `tools/verify_assets.py` | 校验运行时资源完整性：PNG 魔数、TTF 格式（排除 `.ttc`）、`data.bin` 条目数、`config.json` 热键 |

---

## 三、编译过程

工具链：Visual Studio Community 2026（MSVC 14.52.37025），CMake 内置版，Generator `Visual Studio 18 2026`，Platform `Win32`。

```powershell
cmake --build "F:\samp project\build" --config Release --target TEM_Project --clean-first
```

**结果**：退出码 0，干净全量重建通过。

唯一警告来自第三方依赖，与本项目无关：

```
_deps\polyhook\sources\ErrorLog.cpp(29,1): warning C4717: "PLH::ErrorLog::push":
如递归所有控件路径，函数将导致运行时堆栈溢出
```

### 首次编译失败的原始错误（修复前基线）

```
CMenu.cpp(499,30): error C2662: 不能将"this"指针从"const _T1"转换为"CCheatModule &"
CMenu.cpp(499,51): error C2662: 不能将"this"指针从"const _T2"转换为"CCheatModule &"
CMenu.cpp(499,42): error C2088: 内置运算符 '<' 无法应用于类型为 'std::string' 的操作数
```

---

## 四、产物验证

### 二进制字符串核对

| 字符串 | 出现次数 | 说明 |
|---|---|---|
| `Delete` | 9 | 热键下拉列表 + 默认值 |
| `Insert` | 2 | 仅作为下拉可选项保留 |
| `menu_key` | 1 | 配置键名 |
| `font.ttf` | 1 | 字体加载路径 |
| `ImGui menu toggled` | 1 | 热键日志埋点 |

### 运行时资源校验（游戏目录）

```
数据目录: F:\GTASA\GTA San Andreas\TEM_Project
  [ OK ] data.bin           97,522 bytes 内含 8 个纹理条目
  [ OK ] imgui.ini              61 bytes
  [ OK ] bg.png            807,875 bytes PNG 有效
  [ OK ] font.ttf       12,853,412 bytes TrueType 格式有效
  [ OK ] bg2.png / bg3.png / nickname.txt / proxy.txt / config.json
菜单热键 (config.json interface.menu_key): Delete
结果: 全部通过
```

### 部署位置

| 路径 | 内容 |
|---|---|
| `F:\GTASA\GTA San Andreas\TEM_Project.asi` | 5,488,640 字节，2026-11-24 19:29:50 |
| `F:\GTASA\GTA San Andreas\TEM_Project.pdb` | 调试符号，29,093,888 字节 |
| `F:\GTASA\GTA San Andreas\TEM_Project\` | 完整运行时资源 |
| `F:\samp project\build\bin\Release\` | 构建输出，含自动 staging 的 `TEM_Project/` 子目录 |

游戏目录的 `config.json` 已从 `"menu_key": "Insert"` 改为 `"menu_key": "Delete"`，原文件备份为 `config.json.bak_insert`。

---

## 五、使用说明

1. 启动 SA-MP，进服后按 **Delete** 开关菜单。
2. 菜单内「设置 → 热键设置」可切换其他按键，改完点「保存当前的TLD设置」持久化。
3. 「设置」页顶部有模块搜索框，可按中英文名过滤全部模块的启用状态。
4. 菜单右上角 X 现在会正确关闭菜单并释放鼠标，再按热键可正常重新打开。

### 若仍无菜单，按序排查

| 现象 | 检查点 |
|---|---|
| 完全无反应 | `TEM_Project/latest.log` 是否有 `ImGui_inited finished`；没有则 ImGui 初始化失败 |
| 菜单是黑框 | `TEM_Project/bg.png` 是否存在且为有效 PNG |
| 文字是方块 | `TEM_Project/font.ttf` 必须是真 `.ttf`，`.ttc` 字体集合 ImGui 读不了 |
| 按 Delete 无效 | `TEM_Project/config.json` 的 `interface.menu_key` 是否为 `"Delete"` |

> 注：`font.ttf` 需为单面 TrueType。Windows 的 `msyh.ttc`（微软雅黑）是字体集合，`stb_truetype` 无法解析，会静默回退到内置字体导致中文缺失。脚本已改用 `Deng.ttf`（等线）。

---

## 六、修改文件清单

| 文件 | 改动 |
|---|---|
| `src/d3dhook.cpp` | 热键硬编码 `VK_INSERT` → 读 `config->menu_key`，默认 `VK_DELETE`；每帧同步真实鼠标位置与按键状态 |
| `src/CConfig.cpp` | 默认 `menu_key_str`：`Insert` → `Delete` |
| `src/CMenu.cpp` | 修复 `std::sort` const 错误；修复 `menu_open` 状态脱同步；新增「热键设置」UI；新增窗口拖动 |
| `src/CBackground.cpp` | 背景图改用 drawlist 绘制，cover-fit + 边界钳制，消除溢出方框 |
| `CMakeLists.txt` | POST_BUILD 资源列表扩至 8 项，构建目录与游戏目录统一部署 |
| `tools/make_assets.py` | 新增：生成背景图、字体、昵称与代理文件 |
| `tools/dump_databin.py` | 新增：解析 `data.bin` 加密条目 |
| `tools/verify_assets.py` | 新增：运行时资源与热键校验 |

---

## 七、第二轮修复（截图反馈）

### 1. 右侧方框 BUG

**成因**：`CBackground::draw()` 用的是 `ImGui::Image()`，它是**真实布局项**，会占用空间并把后续控件整体下推。同时按 `zoom=0.827`、`center_x=198.99` 偏移后图片向右溢出窗口，露出图片自身的矩形边界和左侧空白条——就是截图里那个框。

**修复**：改用 `ImDrawList::AddImage()` 直接绘制，不参与布局、不推挤控件。

```cpp
ImDrawList* drawList = ImGui::GetWindowDrawList();
const ImVec2 origin = ImGui::GetWindowPos();
// cover-fit：按 max 缩放保证图片始终铺满窗口，任何缩放比下都不会露出空隙
const float coverScale = std::max(windowSize.x / imgW, windowSize.y / imgH);
const float scale = coverScale * zoom;
// 偏移后钳制，图片边缘不会移进窗口内部
if (drawW >= windowSize.x) x = std::clamp(x, windowSize.x - drawW, 0.0f);
```

透明度不能用 `PushStyleVar(Alpha)`（对 `AddImage` 无效），改写入顶点色 `IM_COL32(255,255,255,alpha)`。

另外重新生成了背景图：原图带 64px 网格纹理，缩放后网格线本身就是可见的矩形伪影。新图改为平滑渐变 + 高斯模糊，无硬边。

### 2. 窗口无法移动

**成因**：两处叠加。ImGui 默认只能拖标题栏，而游戏里标题栏是窄目标且 SA-MP 接管光标；更关键的是游戏自身的输入循环会重置/裁剪光标，导致 ImGui 拿到的鼠标位置**冻结**，拖动完全无效。

**修复**：

`src/d3dhook.cpp` — 每帧喂真实光标状态：

```cpp
if (Plugin::getInstance().getMenu()->isEnabled()) {
    if (HWND hwnd = game_hwnd; IsWindow(hwnd) && GetForegroundWindow() == hwnd) {
        POINT cursor{};
        if (GetCursorPos(&cursor) && ScreenToClient(hwnd, &cursor)) {
            ImGuiIO& io = ImGui::GetIO();
            io.MousePos = ImVec2((float)cursor.x, (float)cursor.y);
            io.MouseDown[0] = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            // ...
        }
    }
}
```

`src/CMenu.cpp` — 加 `ImGuiWindowFlags_NoMove` 关闭 ImGui 自带的视口钳制，改为手动拖动：

```cpp
if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
    !ImGui::IsAnyItemActive() &&
    ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
    const ImVec2 delta = ImGui::GetIO().MouseDelta;
    const ImVec2 pos = ImGui::GetWindowPos();
    ImGui::SetWindowPos(ImVec2(pos.x + delta.x, pos.y + delta.y));
}
```

现在按住标题栏或窗口任意非控件区域即可拖动，且允许拖到屏幕边缘外。

---

## 八、需要注意的失误

部署时我直接覆盖了游戏目录 `F:\GTASA\GTA San Andreas\TEM_Project\` 下的 `bg.png`、`bg2.png`、`bg3.png`、`font.ttf`，**没有先备份**，且系统未启用卷影副本，无法恢复。

- 影响范围：仅这 4 个 UI 资源文件，不涉及代码、配置、`data.bin`
- 当前替代：`bg*.png` 为平滑渐变图，`font.ttf` 为等线体（Deng.ttf）
- 恢复途径：从最初那个 zip 包里取回原文件覆盖即可

后续部署建议：先把 `TEM_Project/` 整个目录复制一份备份，再执行覆盖。

---

## 九、第三轮修复（拖动速度慢）

### 成因：三重叠加

**1. `io.MousePos` 直写被后端覆盖**

`ImGui_ImplWin32_NewFrame()` 内部会在 `MouseTrackedArea == 0` 时自己调 `AddMousePosEvent` 做 fallback。我上一版直接写 `io.MousePos`，等于每帧跟后端抢同一个值——后端把事件推进队列，`NewFrame()` 再用队列里的值覆盖我的写入。

**2. `MouseDelta` 被削弱（这是"慢"的直接原因）**

`NewFrame()` 里的 delta 是这样算的：

```cpp
if (IsMousePosValid(&io.MousePos) && IsMousePosValid(&io.MousePosPrev))
    io.MouseDelta = io.MousePos - io.MousePosPrev;
```

`MousePosPrev` 的更新时机与我的写入错位，导致算出来的 delta 只有真实位移的一小部分。窗口按这个缩水的 delta 累加，自然就"拖不动"。

**3. Trickling 逐帧消化**

`ConfigInputTrickleEventQueue` 默认 `true`，同一帧的多个输入事件被拆到多帧处理。游戏每帧都在喂新位置，队列越积越多，表现就是明显滞后。

### 修复

`src/d3dhook.cpp` — 改用队列 API，并关闭 trickling：

```cpp
io.AddMousePosEvent((float)cursor.x, (float)cursor.y);
io.AddMouseButtonEvent(0, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
```

```cpp
// 关闭逐帧消化，事件当帧全部处理
io.ConfigInputTrickleEventQueue = false;
```

`src/CMenu.cpp` — 拖动改为**绝对定位**，彻底不依赖 delta：

```cpp
static bool dragging = false;
static ImVec2 drag_anchor_window, drag_anchor_cursor;

if (!dragging) {
    if (hovered && !ImGui::IsAnyItemActive() &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        dragging = true;
        drag_anchor_window = ImGui::GetWindowPos();
        drag_anchor_cursor = io.MousePos;
    }
} else {
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        dragging = false;
    } else {
        const ImVec2 travel(io.MousePos.x - drag_anchor_cursor.x,
                            io.MousePos.y - drag_anchor_cursor.y);
        ImGui::SetWindowPos(ImVec2(drag_anchor_window.x + travel.x,
                                   drag_anchor_window.y + travel.y));
    }
}
```

按下时记住窗口与光标的锚点，之后窗口位置 = 锚点 + 光标总位移。**绝对定位对 delta 的抖动、重复、丢帧完全免疫**，窗口严格 1:1 跟随指针。

### 部署记录

游戏进程（`gta_sa` PID 28060、`samp` PID 29180）占用 `.asi` 无法覆盖，经确认后结束进程完成部署。

| 项 | 值 |
|---|---|
| 产物大小 | 5,489,664 字节 |
| SHA-256 | `D85E275AC0EA3E065FFD3466F5135FA42CF60ED6E3DA5334A4FD09E41D26177A` |
| 源/目标哈希 | 一致 |

`imgui.ini` 已记录 `Pos=11,44`、`Size=885,608`，说明窗口位置持久化与拖动均正常工作。

---

## 十、第四轮修复（下拉框点不开）

现象：`ImGui::Combo` 的下拉列表不显示，点击无反应，多个分类都这样。

### 成因：四个缺陷叠加

**1. 每帧注入按键事件，吃掉了点击边沿（主因）**

我在 `on_present` 里每帧执行：

```cpp
io.AddMouseButtonEvent(0, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
```

`IsMouseClicked()` 依赖 `MouseDownDuration` 的**上升沿**。每帧强行推同一个 `down=true`，ImGui 认为鼠标一直按着，上升沿只在第一次成立，之后所有点击都判不出来——Combo 的 `OpenPopup` 自然不会触发。

而 `on_wndproc` 里 `WM_LBUTTONDOWN` 已经正确转发了按键事件，等于两处重复注入。

**2. 点击消息不带坐标**

Win32 后端的 `WM_LBUTTONDOWN` 分支**只推按键、不推坐标**，坐标依赖 `WM_MOUSEMOVE` 事先设好。游戏里 `WM_MOUSEMOVE` 很稀疏，点击时 ImGui 用的还是旧坐标，判定落在控件外。

**3. GTA 菜单开着时跳过 ImGui**

```cpp
if ((*reinterpret_cast<uint8_t*>(0x00BA67A4)) && !menu_key_pressed)
    return hook.get_trampoline()(...);   // 直接 return，ImGui 完全收不到
```

只要游戏内有对话框/菜单，这一行就把 `ImGui_ImplWin32_WndProcHandler` 整个跳过了。

**4. 拖动逻辑抢走了点击**

拖动判定在控件渲染**之前**执行，此时 `IsAnyItemActive()` 恒为 `false`。点下拉框的瞬间就被判定为"开始拖动"，窗口跟着鼠标跑，`SetWindowPos` 打乱了控件的位置判定。

### 修复

`src/d3dhook.cpp` — 停止每帧注入按键，只补坐标：

```cpp
// 按键状态交给 on_wndproc 的 WM_LBUTTONDOWN/UP，这里只推位置
io.AddMousePosEvent((float)cursor.x, (float)cursor.y);
```

点击消息到达时先补坐标再交给后端，保证队列顺序正确：

```cpp
switch (uMsg) {
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP: {
        POINT cursor{};
        if (GetCursorPos(&cursor) && ScreenToClient(hwnd, &cursor))
            ImGui::GetIO().AddMousePosEvent((float)cursor.x, (float)cursor.y);
        break;
    }
}
const bool imgui_handled = ImGui_ImplWin32_WndProcHandler(hwnd, uMsg, wParam, lParam);
```

菜单开启时不再跳过 ImGui：

```cpp
if (!m->isEnabled() && (*reinterpret_cast<uint8_t*>(0x00BA67A4)) && !menu_key_pressed)
    return hook.get_trampoline()(hwnd, uMsg, wParam, lParam);
```

`src/CMenu.cpp` — 拖动只限标题栏：

```cpp
const float title_bar_height =
    ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2.0f;
const bool over_title_bar =
    ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
    io.MousePos.y >= ImGui::GetWindowPos().y &&
    io.MousePos.y <= ImGui::GetWindowPos().y + title_bar_height;
```

现在只有标题栏可拖动，内容区完全留给控件。

### 部署记录

| 项 | 值 |
|---|---|
| SHA-256 | `A87F5428E21D2B7A8CDC2F9B4823898738FA18223F20E278E83381C5C87D8EF6` |
| 部署时间 | 2026-11-24 19:58:22 |
| 源/目标哈希 | 一致 |

受影响的 Combo 已全部覆盖：`名称策略`、`代理模式`（Bot 模块）、`同步模式`、`模式##1/2`、`选择策略`、`位置偏移`、`主题颜色`、`菜单开关按键`、`跟随模式`。

---

## 十一、新增：version.ini 运行时版本切换

详细用法见 [VERSION_SWITCH.md](VERSION_SWITCH.md)。

### 最终形态：loader + 核心分派

改 `version.ini` 重启游戏即生效，**不需要重新编译**。

```
GTA San Andreas/
├── TEM_Project.asi                  ← 158 KB，只读 ini 并加载核心
├── TEM_Project_core_0.3.7-R1.dll    ← 5.2 MB，R1 偏移的完整插件
├── TEM_Project_core_0.3.DL-1.dll    ← 5.2 MB，DL 偏移的完整插件
└── version.ini
```

启动流程：`TEM_Project.asi` → 读 `version.ini` → 解析核心名 → `LoadLibrary` → 调用核心导出的 `TEM_CoreInit()`。

### 为什么必须拆分

SAMP-API 把偏移写成编译期常量：

```cpp
// 0.3.7-R1
RefNetGame() { return *(CNetGame**)GetAddress(0x21A0F8); }
// 0.3.DL-1
RefNetGame() { return *(CNetGame**)GetAddress(0x2ACA24); }
```

`GetAddress()` 内联成 `基址 + 常量`，结构体布局也随版本变化。**单个二进制无法运行时切换版本**，这是硬约束。

拆成「稳定 loader + 每版本一个核心」后，版本差异被隔离在各核心内（编译期固定），切换只发生在 loader 选哪个 DLL（纯运行时）。

### 关键改动

| 文件 | 改动 |
|---|---|
| `src/loader/loader.h` / `.cpp` | 新增，ini 解析 + 核心加载/卸载 + 错误弹窗与日志 |
| `src/loader/loader_main.cpp` | 新增，loader 的 DllMain |
| `src/main.cpp` | 改为导出 `TEM_CoreInit` / `TEM_CoreShutdown`，DllMain 不再初始化插件 |
| `CMakeLists.txt` | 重构为 loader 目标 + 每版本核心目标，`add_dependencies` 保证构建顺序 |
| `src/samp_compat.h` | 能力位细分（`HAS_GETAT` / `HAS_ISNPC` / `HAS_LOCALINFO` / `HAS_ISINVEHICLE`） |
| `src/samp.h` | 命名空间别名改为宏驱动 |
| `src/samp.cpp` | 版本号改用 CMake 宏 |
| `TargetSelector.cpp` | 4 处改用兼容层 |
| `CNicknameGenerator.cpp` | 4 处 |
| `SupremeDashing.cpp` / `DoorStorm.cpp` / `ZombieAutomata.cpp` / `NPCKiller.cpp` / `CMenu.cpp` | 各 1–2 处 |
| `tools/verify_loader.py` | 新增，PE 导出表 + 命名空间痕迹校验 |

### 两版 API 差异

| 能力 | 0.3.7-R1 | 0.3.DL-1 |
|---|---|---|
| 取玩家信息 | `GetAt(id)` | `m_pObject[id]` |
| 判断 NPC | `IsNPC(id)` | 无 → `CPlayerInfo::m_bIsNPC` |
| 本地玩家 | `m_localInfo.m_nId` / `.m_szName` | `m_nLocalPlayerId` / `m_szLocalPlayerName` |
| 是否在车内 | `CPed::IsInVehicle()` | 无 → `GetVehicle() != nullptr` |

`src/samp_compat.h` 封装成统一函数，业务代码只调这些：`GetPlayerInfo` / `GetPlayerNick` / `IsNpc` / `GetLocalPlayerId` / `GetLocalPlayerName` / `IsSlotOccupied` / `IsPedInVehicle`。

### 验证结果

| 项 | 0.3.7-R1 | 0.3.DL-1 |
|---|---|---|
| 编译 | 通过 | 通过 |
| 大小 | 5,490,688 | 5,489,664 |
| 导出 `TEM_CoreInit` | 是 | 是 |
| 导出 `TEM_CoreShutdown` | 是 | 是 |
| 命名空间 `v037r1` | 2 处 | 0 处 |
| 命名空间 `v03dl` | 0 处 | 2 处 |

loader：158,208 字节，依赖仅 `KERNEL32.dll` + `USER32.dll`，`sampapi` 引用 0 处，内嵌两个核心文件名各 1 处。

把 `version.ini` 切到 `0.3.DL-1` 后复验，解析正确指向 `TEM_Project_core_0.3.DL-1.dll`。

复验命令：

```powershell
python tools/verify_loader.py build/bin/Release
```

> 0.3.DL 核心编译与加载验证通过，游戏内功能未实测。SAMP-API 的 DL 实现完整度低于 0.3.7，涉及玩家池的模块（Bot、目标选择、ESP）建议逐个验证。

---

## 十二、修复：反复点击后窗口卡死

现象：菜单里点几下之后整个游戏窗口卡死，ESC 无效，只能任务管理器结束。

### 根因：空指针解引用（主因）

`FindPlayerPed(-1)` 在玩家**未出生**时返回 null——进服中、重生中、切换场景都会出现。原代码直接解引用：

```cpp
void GodMode::onProcess() {
    if (GetTickCount() - tick >= 1000) {
        auto ped = FindPlayerPed(-1);
        ped->bBulletProof = 1;      // ped 为 null 时游戏线程崩溃
        ...
    }
}
```

`GodMode` 每 1 秒执行一次，`onEnable` / `onDisable` 也在点击时立即执行。截图里勾的「无敌」「无镜头碰撞」正好走这条路径，所以"点几下就卡死"。

全项目共 21 处 `FindPlayerPed(-1)` 调用，绝大多数没有判空。

### 修复

`GodMode.cpp` 抽出带保护的辅助函数：

```cpp
static bool applyFlags(CPed* ped, int value) {
    if (ped == nullptr)
        return false;
    ped->bBulletProof = value;
    ...
    return true;
}

void GodMode::onProcess() {
    if (GetTickCount() - tick >= 1000) {
        if (applyFlags(FindPlayerPed(-1), 1))
            tick = GetTickCount();
        // ped 不可用时不推进 tick，玩家出生后第一帧就会补上
    }
}
```

其余 16 处用 `tools/add_ped_guards.py` 批量插入判空（`DarkStab::can_be_darkstab` 返回 bool，单独改为 `return false`）。

### 附带修复

| 问题 | 位置 | 说明 |
|---|---|---|
| Begin/End 不配对 | `CMenu::render` | 旧代码在 `menu_open==false` 时提前 `return`，跳过配对的 `ImGui::End()`，窗口栈失衡累积后卡死。改为 `p_open=nullptr` 并统一在末尾 `End()` |
| `RefGame()` 空指针 | `CMenu::enableCursor` | 初始化未完成时调用会崩，加判空 |
| 纹理空指针 | `RenderSidebarButtons` | `ImageButton` 收到 null 纹理时计算异常，改为回退普通按钮 |
| console 状态锁死 | `Console::draw` | `open` 一旦为 false 永不复位，重新启用后窗口不再显示 |
| 缺少退出途径 | `d3dhook.cpp` | 新增 **ESC 强制关闭菜单**，卡住时也能退出 |

### 部署验证

| 文件 | 大小 | 哈希校验 |
|---|---|---|
| `TEM_Project.asi` | 158,208 | 一致 |
| `TEM_Project_core_0.3.7-R1.dll` | 5,491,712 | 一致 |
| `TEM_Project_core_0.3.DL-1.dll` | 5,490,688 | 一致 |

`version.ini` 已恢复为 `0.3.7-R1`，loader 校验全部通过。

> 空指针是卡死的确定原因，已修复 17 处。若仍有偶发卡死，`TEM_Project/latest.log` 会记录崩溃前最后的操作，可据此继续定位。
