# Usage

## grab_frames

Grab JPEG frames from a video file or a stream.

### Options

- `--in <path|url>`
  - Examples:
    - `./demo.mp4`
    - `udp://127.0.0.1:12345?fifo_size=5000000&overrun_nonfatal=1`
- `--out <dir>` output directory
- `--interval-ms <int>` capture interval in milliseconds (default: `200`)
- `--warmup <int>` warmup captures (excluded from the final summary)
- `--measure <int>` measured captures (included in summary)
- `--warmup-no-save <0|1>` do not write warmup images to disk (default: `1`)
- `--mjpeg-q <int>` JPEG quality (FFmpeg MJPEG qscale, lower=better). Typical range 2..10
- `--quiet` reduce per-capture logs
- `--log-level <n>` FFmpeg log level (0=quiet, 32=info, 48=debug)

### Output naming

Files are written under a date folder:

- `OUT/YYYY-MM-DD/shot_<timestamp>_seqN_pts<best_effort_ts>.jpg`

`seqN` is the sequential capture index (starting from 1).

### Timing output

At startup:

- `open_input` – `avformat_open_input`
- `stream_info` – `avformat_find_stream_info`
- `dec_open` – decoder open
- `first_frame` – time to decode the first frame (ensures width/height/pixfmt are known)
- `enc_open` – MJPEG encoder open
- `sws+buffers` – swscale context + output frame buffer allocation
- `total` – total init time

Per measured capture:

- `convert` – colorspace/format conversion via `sws_scale`
- `encode` – MJPEG encode
- `write` – file IO
- `total` – sum of the above

## file2udp

Turn a local file into a simple UDP MPEG-TS stream.

### Options

- `--in <file>` input media file
- `--out <udp-url>` output URL, e.g.
  - `udp://127.0.0.1:12345?pkt_size=1316`
- `--loop` loop the file forever
- `--no-realtime` disable realtime pacing (send as fast as possible)

### What it does

- Demuxes the input file
- Remuxes video into MPEG-TS over UDP
- Applies a bitstream-filter chain for H.264/HEVC:
  - `*_mp4toannexb` (required by MPEG-TS)
  - `dump_extra=freq=all` (repeat SPS/PPS/VPS so late-join receivers can decode)
- Keeps timestamps monotonic across loops

## Build

### Linux (apt)

```bash
sudo apt-get install -y cmake g++ pkg-config \
  libavformat-dev libavcodec-dev libavutil-dev libswscale-dev

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

### Windows (vcpkg + CMake)

This project is compatible with vcpkg.

1) Install FFmpeg via vcpkg:

```powershell
vcpkg install ffmpeg[avcodec,avformat,avutil,swscale] --triplet x64-windows
```

2) Configure & build:

```powershell
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=C:/path/to/vcpkg/scripts/buildsystems/vcpkg.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

> Notes
>
>- If you use `x64-windows-static`, you may need to copy runtime DLLs or link statically.
>- For UDP tests, Windows Firewall may prompt you to allow UDP traffic on localhost.
