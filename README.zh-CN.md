下面是一份可以直接放进你项目里的**完整文档（Windows 为主，兼顾 Linux/macOS）**。我按“你现在已能正常跑通”的状态来写，覆盖：目标、架构、构建、运行（文件/UDP 流）、warmup+性能统计、脚本测试、常见问题与排障。

---

# FFmpeg 视频流截图工具文档

## 1. 项目简介

本项目提供两个可执行程序，基于 **C/C++ + FFmpeg** 实现：

- **file2udp**：将本地视频文件 remux 成 **UDP MPEG-TS** 流（支持循环、实时节奏推送），用于构造“简单视频流输入”。

- **grab_frames**：从 **视频文件/视频流**读取、解码，按指定时间间隔截取帧并保存为 **JPG**。同时输出关键流程耗时，并使用 **warmup** 排除冷启动影响，保证性能统计更真实。

适用输入：

- 本地文件：`demo.mp4` / `*.mkv` / `*.ts` 等（取决于 FFmpeg 支持）

- 流：`udp://`（本项目内置）、也可扩展到 `rtsp://`、`http(s)://` 等

---

## 2. 功能概览

### 2.1 file2udp（文件 → UDP 流）

- 输入：本地文件

- 输出：`udp://ip:port?...`（MPEG-TS 容器）

- 支持：
  
  - `--loop` 循环推流
  
  - 尽量保持时间戳单调
  
  - 适合做测试/压测输入源

### 2.2 grab_frames（截图器）

- 输入：文件或流（URL）

- 输出：JPG 图片到目录

- 截图策略：
  
  - `--interval-ms N`：每 N 毫秒保存一张（基于解码帧到达与时间判断）

- 性能统计：
  
  - `--warmup W`：前 W 次截图作为预热（不计入统计）
  
  - `--measure M`：统计后续 M 次截图
  
  - `--warmup-no-save 1`：预热阶段不落盘（默认推荐）

- 输出关键耗时：
  
  - 初始化阶段：open_input / stream_info / dec_open / enc_open / sws+buffers / total
  
  - 每次截图：convert(sws) / encode(mjpeg) / write(file) / total
  
  - Summary：排除 warmup 后的 avg/min/max

---

## 3. 目录结构（建议）

```
ffmpeg_frame_grabber_jpg/
  CMakeLists.txt
  src/
    file2udp.cpp
    grab_frames.cpp
  test.ps1
  demo.mp4
  build/               # cmake 输出
  test_out/            # 测试输出（脚本生成）
    shots_file/
    shots_udp/
    logs/
```

---

## 4. Windows 构建与依赖（推荐 vcpkg）

### 4.1 安装 vcpkg + FFmpeg

```powershell
git clone https://github.com/microsoft/vcpkg
cd vcpkg
.\bootstrap-vcpkg.bat
.\vcpkg.exe install ffmpeg --triplet x64-windows
```

### 4.2 配置 + 生成 VS 工程

```powershell
$VCPKG="C:\dev\vcpkg"   # 改成你自己的 vcpkg 根目录

cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows
```

### 4.3 编译 Release

```powershell
cmake --build build --config Release
```

产物：

- `build\Release\file2udp.exe`

- `build\Release\grab_frames.exe`

> 注意：VS 生成器下 `-DCMAKE_BUILD_TYPE=Release` 基本不生效，真正的 Release 用 `--config Release`。

---

## 5. Linux/macOS 构建（pkg-config）

（以 Ubuntu 为例）

```bash
sudo apt-get install -y pkg-config libavformat-dev libavcodec-dev libavutil-dev libswscale-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

---

## 6. 运行方式

### 6.1 从文件直接截图（推荐先验证这一条）

```powershell
.\build\Release\grab_frames.exe `
  --in .\demo.mp4 `
  --out .\shots `
  --interval-ms 200 `
  --warmup 2 `
  --measure 10 `
  --warmup-no-save 1
```

你会得到：

- `.\shots\...*.jpg`

- 控制台打印 init timings + summary（avg/min/max）

---

### 6.2 将文件制作成 UDP 流，再从流截图（“简单视频流输入”）

#### 1) 推流（保持运行）

```powershell
.\build\Release\file2udp.exe `
  --in .\demo.mp4 `
  --out "udp://127.0.0.1:12345?pkt_size=1316" `
  --loop
```

#### 2) 另开一个终端抓图

```powershell
.\build\Release\grab_frames.exe `
  --in "udp://127.0.0.1:12345?fifo_size=5000000&overrun_nonfatal=1" `
  --out .\shots_udp `
  --interval-ms 200 `
  --warmup 2 `
  --measure 10 `
  --warmup-no-save 1
```

参数建议说明：

- `pkt_size=1316`：常见 TS/UDP 分包大小

- `fifo_size`：接收缓冲，避免短暂抖动导致丢包

- `overrun_nonfatal=1`：缓冲溢出时尽量不中断

---

## 7. Warmup 与性能统计说明（核心）

### 7.1 为什么需要 warmup

在 Windows 上，第一次运行通常包含：

- DLL 装载/首次分页

- FFmpeg codec/context 初始化

- swscale 初始化

- 文件系统缓存建立  
  这些都会显著拖慢第一次/前几次截图。如果直接统计前几次，会导致结果失真。

### 7.2 本项目的策略

- 默认 **warmup=2**：前 2 次截图不计入统计

- 默认 **measure=10**：统计之后的 10 次

- 建议打开 `--warmup-no-save 1`：
  
  - warmup 阶段不落盘，避免 I/O 干扰 warmup
  
  - 统计阶段才落盘并计时 write

### 7.3 输出内容

- **Init timings**：一次性输出，衡量启动成本

- **Per-capture timings**：每次截图 convert/encode/write/total

- **Summary**：排除 warmup 的 avg/min/max，用于对比不同机器、不同参数、不同输入流的性能

---

## 8. 一键测试脚本（test.ps1）

项目根目录提供 `test.ps1`，用于自动化验证：

- 文件模式：`demo.mp4 -> grab_frames -> 生成 JPG`

- UDP 模式：`demo.mp4 -> file2udp -> grab_frames -> 生成 JPG`

- 自动校验：生成 JPG 数量是否达到期望（默认期望=measure，因为 warmup 不保存）

- 自动收集日志：stdout/stderr 分离并合并为 merged

### 8.1 运行

```powershell
cmake --build build --config Release
.\test.ps1 -Config Release -Mode both -Video .\demo.mp4
```

可选：

```powershell
# 只测文件
.\test.ps1 -Mode file

# 只测 UDP，改端口/间隔
.\test.ps1 -Mode udp -Port 22345 -IntervalMs 100
```

### 8.2 输出位置

- JPG：
  
  - `test_out\shots_file\...*.jpg`
  
  - `test_out\shots_udp\...*.jpg`

- 日志：
  
  - `test_out\logs\grab_*.merged.log`
  
  - `test_out\logs\file2udp_*.merged.log`

---

## 9. 常见问题与排障

### 9.1 CMake 找不到 vcpkg toolchain

症状：

- `Could not find toolchain file ... vcpkg.cmake`

处理：

1. 确认文件存在：

```powershell
Test-Path "C:\dev\vcpkg\scripts\buildsystems\vcpkg.cmake"
```

2. 删除旧 build 重新配置：

```powershell
Remove-Item -Recurse -Force .\build
```

---

### 9.2 PowerShell URL/变量拼接异常（特别是 `?`）

症状：

- URL 里端口消失，出现 `udp://127.0.0.1:=1316`

原因：

- `"$Port?pkt_size=1316"` 会被解析成变量 `$Port?pkt_size`

正确写法：

- `"udp://127.0.0.1:${Port}?pkt_size=1316"`

---

### 9.3 Start-Process 重定向报错

症状：

- `RedirectStandardOutput 和 RedirectStandardError 相同`

处理：

- stdout/stderr 需写到不同文件，再手动合并（脚本已修复）

---

### 9.4 生成 JPG 数量不足

可能原因：

- 输入流帧率低/断流

- `interval-ms` 太小导致实际达不到期望

- 输出目录权限/磁盘写入失败

建议：

- 查看 `test_out\logs\grab_*.merged.log` 中的 error 行

- 适当增大 `interval-ms`，比如 200~500ms 做基线

---

## 10. 性能建议（实践经验）

- 测性能时尽量：
  
  - 输出到 SSD
  
  - 关闭杀软对输出目录的实时扫描（会影响 write）
  
  - `--warmup-no-save 1` 开启
  
  - 固定 `--measure` 次数，便于横向对比

- 如果你要测“纯解码+转换性能”：
  
  - 可以加一个 `--no-write`（后续可扩展），排除磁盘 I/O 干扰

---

## 11. 你后续可能要的增强（可选路线）

- 支持 RTSP：添加 `--rtsp-tcp 1`、超时、断流重连策略

- 多线程流水线：解码与写盘分线程，减少 I/O 对解码的阻塞

- 结构化性能输出：将 Summary 输出为 JSON/CSV（便于自动化对比）

- 支持按关键帧截图、按固定 FPS 输出等策略

---

如果你想把这份文档直接变成项目里的 `README.md + docs/` 结构，我也可以按你现在仓库的文件布局，把文档拆成：

- `README.md`（快速开始）

- `docs/BUILD_WINDOWS.md`

- `docs/USAGE.md`

- `docs/PERF.md`

- `docs/TROUBLESHOOTING.md`
