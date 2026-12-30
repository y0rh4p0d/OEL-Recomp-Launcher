# OEL Recomp Launcher

为 **Operation Eternal Liberation (Recomp)** 制作的纯原生 **C++20 / Win32 / GDI+** 单文件启动器，**无 Python、无 .NET、无额外 DLL 依赖**。

## 特性

- **轻量单文件**：编译产物 `OEL-Recomp-Launcher.exe` 约 **3.5 MB**（含内嵌高清底图 `assets/pic1.png`、矢量标题 `assets/logo.svg` 与应用图标 `assets/oel.ico`）。
- **极简无边框主页**：全幅背景搭配原生 GDI+ 矢量渲染标题，默认按屏幕分辨率 **60%**（16:9，且自动限制在工作区内）居中显示；支持按住背景拖动窗口，仅保留左下角 **「设置」** / **「开始游戏」** 与右上角最小化 / 关闭按钮。
- **Ace Combat Infinity 风格设置 HUD**（点击 **「设置」** 展开）：
  - 支持鼠标点击、**鼠标滚轮快速调整项目/切页**、`Q / E` 切换分类、`↑ / ↓` 选择、`← / →` 调整、`Enter` 编辑或执行、`Esc` 返回。
  - **画面与 VR 设置**：完整映射并校验 `config.ini` 中的显示模式、垂直同步、具体渲染分辨率（11 档预设，同步联动 OpenXR VR 分辨率倍率）、帧率上限（支持跟随显示器刷新率）、各向异性过滤、VR 模式与 HUD 参数；保留 `config.ini` 原有注释与未知节。
  - **路径与 N2N 联机**：自由配置游戏目录与 N2N 目录；自动扫描 `Client\*.conf`；启动游戏前自动提权启动 N2N，内置 `--n2n-helper` 单次 UAC 托管，**退出或停止 N2N 零二次 UAC**；支持等待虚拟网卡就绪、自动绑定 `[RPCN] BindAddress`、最小化控制台、退出游戏停止 N2N、实时调整主页缩放比例（40%–90%）。
  - **联机与系统**：`[RPCN]`、`[GameServer]`、`[Game]`、`[System]`、`[Audio]`、`[Input]` 全部可配置，并支持临时离线模式（退出游戏后自动恢复原 `Host`/`Url`）。
  - **TSS 与文件校验**：管理 `NPWR04428_00-0..14.tss` 与可选槽位 15 覆盖层（本地导入 / WinHTTP 下载）；原生 Windows `BCrypt` SHA-256 校验（内嵌 `NPUB31347` 2.11 校验清单）；Windows 防火墙预检与一键放行 `game.exe`。
  - **可扩展存档工具**：支持本地 `.tdt` 存档（CRC-32 / BZIP2）、可扩展的 `save_fields.ini` 字段定义、Penalty Rank 重置、Co-Op Matching Rate 恢复至 1550、活动机体 / 涂装 / 徽章 / 昵称 / 无线电解锁与 `.before-unlocks.json` 快照回滚、TUS 备份浏览与 New Game Override。

## 目录结构

```text
├── CMakeLists.txt
├── LICENSE                # GNU AGPL v3.0
├── README.md
├── save_fields.ini        # 默认可扩展存档字段定义
├── assets/
│   ├── logo.svg           # 主页矢量标题 Logo
│   ├── oel.ico            # 应用程序图标
│   └── pic1.png           # 主页背景底图
└── src/
    ├── main.cpp           # 主窗口、矢量 Logo 与启动流程
    ├── aci_menu.hpp/.cpp  # Ace Combat Infinity 风格设置 HUD
    ├── settings.hpp       # 保留注释的 INI 解析器与启动器设置
    ├── n2n.hpp            # N2N 托管与单次 UAC Helper
    ├── firewall.hpp       # Windows 防火墙检查与修复
    ├── verify.hpp         # BCrypt SHA-256 游戏文件校验
    ├── tss.hpp            # TSS 槽位管理与下载
    ├── saves.hpp          # 存档解析、修改与解锁逻辑
    ├── unlock_data.hpp    # 活动解锁项清单
    ├── net_info.hpp       # 网卡 / IPv4 探测
    ├── updater.hpp        # 上游版本更新检查
    ├── util.hpp           # Win32 / UTF-8 / 原子读写工具
    ├── resource.h / resources.rc / app.manifest
```

## 编译方法

需要 **Windows 10/11 (x64)**、**CMake ≥ 3.20**、**Ninja**、**LLVM (`clang++` + `llvm-rc`)** 与 **Visual Studio MSVC x64 工具链（Windows SDK）**：

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_RC_COMPILER=llvm-rc
cmake --build build
```

编译产物位于 `build\OEL-Recomp-Launcher.exe`，首次运行后会在同目录生成 `launcher.ini`。

## 开源协议

本项目采用 **[GNU Affero General Public License v3.0 (AGPL-3.0)](LICENSE)** 开源协议。
