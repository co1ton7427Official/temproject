# 版本切换说明（version.ini，运行时生效）

## 用法

改 `version.ini`，**重启游戏**即可，不需要重新编译：

```ini
[version]
version = 0.3.DL-1
```

可选值：

| version | 说明 |
|---|---|
| `0.3.7-R1` | 最常用的 SA-MP 版本（默认） |
| `0.3.DL-1` | SA-MP 0.3DL（支持自定义模型） |

填错时游戏启动会弹窗提示，并列出所有可选值，同时在 `TEM_Project/loader.log` 里记录。

## 工作原理

```
GTA San Andreas/
├── TEM_Project.asi                  ← 158 KB，只负责读 ini 并加载核心
├── TEM_Project_core_0.3.7-R1.dll    ← 5.2 MB，真正的插件（R1 偏移）
├── TEM_Project_core_0.3.DL-1.dll    ← 5.2 MB，真正的插件（DL 偏移）
└── version.ini                    ← 你改这个
```

启动流程：

1. `TEM_Project.asi` 被游戏加载
2. 读 `version.ini` 的 `version` 值
3. 解析到对应核心 DLL 名
4. `LoadLibrary` 加载核心，调用其导出的 `TEM_CoreInit()`
5. 核心初始化插件（D3D 钩子、菜单、功能模块）

loader 只依赖 `KERNEL32.dll` 和 `USER32.dll`，**完全不链接 SAMP-API**，所以它自身不带任何版本相关代码。

## 为什么必须拆成 loader + 核心

SAMP-API 把每个版本的内存偏移写成**编译期常量**：

```cpp
// 0.3.7-R1
CNetGame*& RefNetGame() { return *(CNetGame**)GetAddress(0x21A0F8); }
// 0.3.DL-1
CNetGame*& RefNetGame() { return *(CNetGame**)GetAddress(0x2ACA24); }
```

`GetAddress()` 内联成 `基址 + 常量`，结构体布局也随版本变化。**单个二进制无法在运行时切换版本**——这是硬约束，不是实现选择。

拆成「稳定的 loader + 每版本一个核心」后：

- 版本差异被隔离在各自的核心 DLL 里，编译期固定
- 切换只发生在 loader 选哪个 DLL，是纯运行时行为
- 加新版本只需新增一个核心目标，loader 无需改动

## 构建

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A Win32 -DPluginSDK_ROOT=./_deps/plugin-sdk
cmake --build build --config Release --target TEM_Project
```

一次构建产出 loader 和全部核心。只想构建部分版本时：

```powershell
cmake -S . -B build -A Win32 -DTLD_BUILD_VERSIONS="0.3.7-R1"
```

## 两版 API 差异

| 能力 | 0.3.7-R1 | 0.3.DL-1 |
|---|---|---|
| 取玩家信息 | `GetAt(id)` | `m_pObject[id]` |
| 判断 NPC | `IsNPC(id)` | 无 → `CPlayerInfo::m_bIsNPC` |
| 本地玩家 | `m_localInfo.m_nId` / `.m_szName` | `m_nLocalPlayerId` / `m_szLocalPlayerName` |
| 是否在车内 | `CPed::IsInVehicle()` | 无 → `GetVehicle() != nullptr` |

`src/samp_compat.h` 把这些封装成统一函数，业务代码只调这些函数：

`GetPlayerInfo` / `GetPlayerNick` / `IsNpc` / `GetLocalPlayerId` / `GetLocalPlayerName` / `IsSlotOccupied` / `IsPedInVehicle`

具体走哪条分支由每个核心的编译定义决定（见 `CMakeLists.txt` 的 `TLD_KNOWN_VERSIONS` 能力位）。

## 验证结果

| 项 | 0.3.7-R1 核心 | 0.3.DL-1 核心 |
|---|---|---|
| 编译 | 通过 | 通过 |
| 导出 `TEM_CoreInit` | 是 | 是 |
| 导出 `TEM_CoreShutdown` | 是 | 是 |
| 命名空间痕迹 | `v037r1`=2, `v03dl`=0 | `v037r1`=0, `v03dl`=2 |

loader：158,208 字节，`sampapi` 引用 0 处，内嵌两个核心文件名各 1 处。

两个核心的命名空间痕迹互不包含，证明各自链接了正确的 SAMP-API 版本。

复验命令：

```powershell
python tools/verify_loader.py build/bin/Release
```

> 0.3.DL 核心编译与加载验证通过，但**游戏内功能未实测**。SAMP-API 的 DL 实现完整度低于 0.3.7，涉及玩家池的模块（Bot、目标选择、ESP）建议逐个验证。
