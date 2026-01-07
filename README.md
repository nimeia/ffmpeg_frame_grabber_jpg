# FFmpeg Frame Grabber (JPEG)

A small C++ (FFmpeg) demo that **grabs JPEG images from a video file or a live video stream**.

It contains two CLI tools:

- `grab_frames` – decode video and periodically save frames as **.jpg**
- `file2udp` – remux a local file to a simple **UDP MPEG-TS** stream for testing

## Features

- Extract frames at a fixed interval (`--interval-ms`)
- JPEG output (`.jpg`) with configurable quality (`--mjpeg-q`)
- **Warmup + measurement** mode for more realistic performance numbers:
  - warmup runs are excluded from the summary
  - optional `--warmup-no-save` to avoid disk IO during warmup
- Per-capture timing breakdown: convert (SWS), encode (MJPEG), write (IO)
- Streaming test helper (`file2udp`) that:
  - outputs MPEG-TS over UDP
  - keeps timestamps monotonic when looping
  - repeats codec parameter sets so late-join receivers can decode

## Quick start (Linux)

### 1) Build

```bash
sudo apt-get update
sudo apt-get install -y cmake g++ pkg-config \
  libavformat-dev libavcodec-dev libavutil-dev libswscale-dev

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

### 2) Grab frames from a file

```bash
./build/grab_frames \
  --in ./demo.mp4 \
  --out ./shots \
  --interval-ms 200 \
  --warmup 2 \
  --measure 10 \
  --warmup-no-save 1
```

Outputs:

- `./shots/YYYY-MM-DD/shot_<timestamp>_seqN_ptsXXXXX.jpg`

### 3) Create a local UDP stream and grab frames from it

Terminal A (streamer):

```bash
./build/file2udp \
  --in ./demo.mp4 \
  --out "udp://127.0.0.1:12345?pkt_size=1316" \
  --loop
```

Terminal B (grabber):

```bash
./build/grab_frames \
  --in "udp://127.0.0.1:12345?fifo_size=5000000&overrun_nonfatal=1" \
  --out ./shots_udp \
  --interval-ms 200 \
  --warmup 2 \
  --measure 10 \
  --warmup-no-save 1
```

## Quick start (Windows, Visual Studio + vcpkg)

This project can build on Windows **without pkg-config** by using **vcpkg**.

### 1) Install FFmpeg via vcpkg

```powershell
git clone https://github.com/microsoft/vcpkg
cd vcpkg
.\bootstrap-vcpkg.bat
.\vcpkg.exe install ffmpeg --triplet x64-windows
```

### 2) Configure + build

From the project root:

```powershell
$VCPKG = "C:\path\to\vcpkg"  # change me
cmake -S . -B build `
  -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG\scripts\buildsystems\vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows

cmake --build build --config Release
```

Executables will be in:

- `build\Release\grab_frames.exe`
- `build\Release\file2udp.exe`

### 3) Grab frames from a file

```powershell
.\build\Release\grab_frames.exe `
  --in .\demo.mp4 `
  --out .\shots `
  --interval-ms 200 `
  --warmup 2 `
  --measure 10 `
  --warmup-no-save 1
```

### 4) Create a local UDP stream and grab frames from it

Terminal A (streamer):

```powershell
.\build\Release\file2udp.exe `
  --in .\demo.mp4 `
  --out "udp://127.0.0.1:12345?pkt_size=1316" `
  --loop
```

Terminal B (grabber):

```powershell
.\build\Release\grab_frames.exe `
  --in "udp://127.0.0.1:12345?fifo_size=5000000&overrun_nonfatal=1" `
  --out .\shots_udp `
  --interval-ms 200 `
  --warmup 2 `
  --measure 10 `
  --warmup-no-save 1
```

## Notes

- Performance numbers depend on CPU/disk. For stable results:
  - use Release build
  - keep `--warmup-no-save 1` during warmup (or measure on a fast disk)
  - run multiple times and average
- For UDP input, the code bumps FFmpeg probing defaults (`probesize`, `analyzeduration`) a bit to reliably discover width/height.

## Docs

- Usage details: `docs/USAGE.md`
- Perf & warmup methodology: `docs/PERF.md`
- Design notes: `docs/DESIGN.md`

## License

MIT (see `LICENSE`)
