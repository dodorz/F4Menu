# F4Menu

Windows 文件启动器与配置工具。纯 C + Win32 API 编写，无第三方依赖。

## 功能

- **配置模式**：双击运行，打开 GUI 管理程序关联列表（添加/编辑/删除）
- **启动模式**：通过命令行传入文件路径，弹出右键菜单选择用哪个程序打开

## 使用方法

### 配置模式

直接双击 `F4Menu.exe`，在界面中管理程序列表：

| 字段 | 说明 |
|------|------|
| 名称 | 程序显示名称 |
| 命令 | 程序路径加启动参数，写在同一行（支持 `%ENV%` 环境变量、`$(...)` 命令替换和 `%1`/`%*` 占位符） |
| 起始目录 | 工作目录 |
| 图标 | 图标文件路径（同样支持 `%ENV%` 和 `$(...)`；留空则用命令里的程序图标） |
| 类型 | 匹配的文件扩展名，逗号分隔（如 `txt,log,md`） |
| 模式 | 独立（每个文件单独启动）/ 合并（多个文件传给同一实例） |
| 窗口 | 常规 / 最大化 / 最小化 |

“浏览…”只替换命令里的程序部分，后面已经写好的参数会保留。

窗口底部的“编辑配置”按钮用外部编辑器打开 `F4Menu.ini` 本身，编辑器由配置文件
`[General]` 里的 `TextEditor` 指定（见下）；编辑完回到主界面时，如果文件改过，
列表会自动重新读取，不会用内存里的旧列表盖掉手改的内容。

### 配置文件格式

`F4Menu.ini`（UTF-8）里**一个段就是一个程序**：

- **段名 = 程序显示名称**，段在文件中的先后顺序 = 界面列表顺序（段名里有空格没问题）
- **带 `Path` 的段才会被读取**；`[General]` 存放默认值；其余段、注释和空行在保存时原样保留，可以随意放自己的备注或别的工具的配置
- 增加一个程序 = 贴一段，删除一个程序 = 删一段，不需要维护任何计数

```ini
[General]
DefaultMode=separate        ; 所有未单独指定 Mode 的程序都用这个
DefaultWindow=normal
TextEditor=记事本            ; “编辑配置”按钮用什么打开本文件：节名，或直接写路径/命令

[记事本]
Path=%SystemRoot%\System32\notepad.exe
Icon=%SystemRoot%\System32\notepad.exe,0
Mode=merge                  ; merge = 多个文件交给同一个实例
Window=min                  ; min = 最小化
Type=txt,ini,log,md

[JPEGView]
Path=scoopx JPEGView
Type=jpg,jpeg,png
```

| 键 | 说明 |
|----|------|
| `Path` | 命令：程序加参数，写法见下 |
| `Start` | 起始目录 |
| `Icon` | 图标，格式为 `图标文件,图标序号`（通常与 `Path` 里的程序一致；路径同样支持 `%ENV%` 和 `$(...)`） |
| `Type` | 匹配的文件扩展名，逗号分隔 |
| `Mode` | `separate`（每个文件单独启动）/ `merge`（多个文件传给同一实例） |
| `Window` | `normal` / `max` / `min` |

`[General]` 里的键：

| 键 | 说明 |
|----|------|
| `DefaultMode` | 未写 `Mode` 的程序用哪种模式（`separate` / `merge`） |
| `DefaultWindow` | 未写 `Window` 的程序用哪种窗口状态（`normal` / `max` / `min`） |
| `TextEditor` | 用什么打开文本文件（即“编辑配置”按钮打开的 `F4Menu.ini`）：填**下面某个程序的节名**（如 `记事本`，用它自己的命令，文件自动追加到末尾或放到 `%1`），或**直接写路径/命令行**（如 `%SystemRoot%\System32\notepad.exe`、`scoopx Notepad3`，同样支持 `%ENV%`、`$(...)`、`%1` 占位符）。留空则用系统默认的 `.ini` 打开方式 |

`Path`（命令）的写法：

- 整条命令就是「程序 + 参数」，程序部分可以加引号、也可以不加：
  `"C:\Program Files\App\App.exe" -x` 和 `C:\Program Files\App\App.exe -x` 等价。
  不加引号时，程序取「从头开始、确实存在的最长一段」，因此路径里有空格也不会被拆错
- 程序也可以只写命令名，按 PATH 查找（含 `PATHEXT` 里的扩展名，所以 `scoopx` 会找到 `scoopx.bat`）：
  先当前目录和 F4Menu 所在目录，再依次试 PATH 的每一条，最后是系统和 Windows 目录。
  查不到才把菜单项显示为灰色；`.bat` / `.cmd` 这类脚本交给 shell 启动
- `$(命令)` 在读配置时（以及“编辑程序”点“确定”时）执行，取输出的第一行作为值
  （用 `\r` 原地刷新的进度行会被忽略，比如 `scoopx binpath` 会先打印安装进度），
  结果只缓存在内存里（状态数据）；INI、主界面和编辑窗口始终显示 `$(...)` 原文
  （命令由 `cmd.exe /d /s /c` 执行，隐藏窗口、15 秒超时，例如 `Path=$(where.exe notepad.exe)`；
  超时或被终止的命令不当成答案：该 `$(...)` 原样保留、结果不进任何缓存，下次运行再重试；
  同一次读取里 `Path` 和 `Icon` 写同一条命令只会执行一次）
- 参数里的 `%1`...`%9` / `%*` 是文件占位符：`%1` 是第 1 个文件、`%2` 是第 2 个、`%*` 是全部文件
  （自动加引号、空格分隔），`%%` 是一个 `%`；`%0` 和其它 `%x` 原样保留（给 `.bat` 用）
- 命令里**不写**占位符时，文件自动追加到命令末尾（独立模式下每个文件启动一次）；
  **写了**占位符就完全由你排版，不会再自动追加
- 段名在比较时忽略大小写，因此名字重复的程序会自动加 `#2`、`#3` 后缀
- 段内 `[段名]` 之后的注释以及本程序不认识的键会在保存时保留
- 想让某项注释跟着某个程序走，把注释写在它的 `[段名]` 行之后（段名之前的注释属于文件顶部）
- 旧格式的 `Param` 键仍然会被读取，读入时直接并到 `Path`；保存一次之后就只剩 `Path` 一行
- 由更旧的版本（`[General] Count=N` + `[ProgramN]` 编号段）写出的配置文件可以直接读取，
  在程序里保存一次之后就变成新格式，旧计数和 `Main` 字段自动丢弃

### 启动模式

```bash
F4Menu.exe <file1> [file2] ...
```

程序根据文件扩展名匹配已配置的程序，弹出菜单供选择。

### 命令行参数

| 参数 | 作用 |
|---|---|
| `F4Menu.exe` | 不带文件参数：打开配置窗口 |
| `F4Menu.exe <file1> [file2] ...` | 启动模式，弹出“打开方式”菜单 |
| `/ini <路径>` | 用指定的 INI 代替 exe 旁边的 `F4Menu.ini`（缓存也放到该 INI 旁边） |
| `/precache` | 不开窗口，把 INI 里所有程序的 `Path` / `Icon` 解析一遍（含 `$(...)` 命令）并把图标解码进缓存，写完缓存就退出；适合安装或升级后预热，免得右键菜单第一次卡在命令上 |
| `/timing-selftest` | 开发诊断，配合 `F4MENU_TIMING=1` 验证计时日志可写（见下文） |

`/precache` 可以和 `/ini` 一起用；超时或被终止的 `$(...)` 不会被写进缓存（下次运行再重试），
命令本身不输出任何内容，成功与否看退出码（恒为 0）和缓存文件时间戳。

### 配置关联

将以下命令注册为 `.txt` 等文件类型的打开方式：

```
F4Menu.exe "%1"
```

或在右键菜单中调用：

```
F4Menu.exe "%1" "%2" "%3"
```

## 构建

### 前置条件

- [Visual Studio Build Tools](https://visualstudio.microsoft.com/visual-cpp-build-tools/) 或完整 Visual Studio

### 构建命令

```powershell
.\build.ps1                    # Release x64（默认）
.\build.ps1 -Platform Win32    # Release Win32
.\build.ps1 -Clean             # 清理构建产物
.\build.ps1 -Verbose           # 显示详细编译输出
```

也可以使用 `.bat` 包装：

```bat
build.bat                  &rem x64
build.bat Win32            &rem Win32
build.bat x64 clean        &rem 清理
```

### 启动耗时埋点

`build-timing.bat` 构建同一个发布版本（`build-timing.bat [x64|Win32|ARM64] [clean]`；
找不到 MSBuild 时退回 Developer 命令行里的 `cl` 直接编译），
埋点只在运行时设置 `F4MENU_TIMING=1` 后生效，平时不影响启动速度：

```bat
set F4MENU_TIMING=1
F4Menu.exe "C:\path\to\file.jpg"    &rem 启动模式
F4Menu.exe                           &rem 配置模式
```

也可以直接用 `run-timing.bat` 自动设好环境变量（参数原样传给 F4Menu）：

```bat
run-timing.bat                           &rem 配置模式
run-timing.bat "C:\path\to\file.jpg"    &rem 启动模式
```

每次运行向 `%USERPROFILE%\Sync\Temp\F4Menu-timing.log` 追加一段记录
（可用 `F4MENU_TIMING_FILE` 改路径），每行是「累计毫秒 距上一行毫秒 阶段」，
末尾的 `summary` 汇总文件探测、PATH 搜索、`$(...)` 命令和图标各阶段的数量与耗时。
对比不同运行前先删掉这个日志；想测冷启动再删掉
`%LOCALAPPDATA%\F4Menu\F4Menu.icons.cache`（用 `/ini` 时缓存在 INI 旁边）。

`Sync\Temp` 不可写（或文件被同步工具锁住）时会依次退回
`%LOCALAPPDATA%\F4Menu\F4Menu-timing.log` 和 exe 旁边的 `F4Menu-timing.log`，
全都写不了会弹框提示而不是默默失败。验证二进制里有没有埋点、能不能写文件：

```bat
set F4MENU_TIMING=1
F4Menu.exe /timing-selftest
```

它会写一段记录、弹框告诉你日志的实际路径，然后直接退出（不显示任何界面）。

## 缓存文件

程序目录只读也没关系：没有用 `/ini` 时缓存放在 `%LOCALAPPDATA%\F4Menu\`，
用了 `/ini` 时放在 INI 旁边（`foo.ini` → `foo.<后缀>`）。

| 文件 | 内容 |
|------|------|
| `F4Menu.icons.cache` | 解码后的图标位图（HICON），配置模式和首次启动用 |
| `F4Menu.menu.cache` | 已经画好的菜单尺寸位图（按图标源 + 菜单尺寸），右键热启动直接读它，不再解码/绘制 |
| `F4Menu.paths.cache` | 已解析的命令/图标路径，键是 `%ENV%` 展开后的原文；PATH/PATHEXT 变化时整份失效 |
| `F4Menu.subst.cache` | `$(...)` 的输出，TTL 由 `F4MENU_SUBST_TTL_MIN` 控制（分钟，默认 60，0=不缓存） |

删除这些文件即可强制重新生成。路径缓存对“解析到的文件当时存在”的条目信任 12 小时，
对“没解析到”的条目只信任 10 分钟（装了新程序后很快能看到）；期间如果程序被删除，
菜单项本身仍会因为 `PathExists` 检查而变灰。

## 项目结构

```
F4Menu/
├── F4Menu.c          # 源代码
├── F4Menu.rc         # 资源脚本（图标）
├── F4Menu.vcxproj    # MSBuild 项目文件
├── version.h         # 版本号（发布时由 CI 按 tag 覆盖，本地构建用它）
├── build.ps1         # PowerShell 构建脚本
├── build.bat         # 批处理构建包装
├── build-timing.bat  # 构建带启动耗时埋点的版本
├── run-timing.bat    # 带着埋点开关运行（自动设置 F4MENU_TIMING）
└── F4Menu.ini        # 运行时配置（界面里管理，也可直接编辑）
```

## 版本号

版本以 git tag 为准（`0.1.0`、`0.1.0-rc1` 这样的形式触发发布）：

- `version.h` 供**本地构建**使用（“关于”对话框和 exe 文件属性），改版本时同步更新它
- 发布流水线会用 tag 覆盖 `version.h`，所以 CI 产物里的版本一定等于 tag
- 配置文件格式发生不兼容变化时按次版本号递增（`0.0.x` → `0.1.0`）

## 兼容性

- Windows XP ~ Windows 11
- 32 位 / 64 位
- 静态链接运行时（`/MT`），无需安装 VC++ 运行库
