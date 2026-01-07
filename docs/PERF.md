# Performance & warmup

The goal of the built-in timing output is to help you measure frame-grabbing cost with less noise.

## Why warmup matters

The first few captures often include one-time overhead, such as:

- decoder/encoder internal allocation
- CPU cache & branch predictor warming
- filesystem caches & directory creation

Therefore `grab_frames` supports **warmup**:

- `--warmup N` – performs N captures that are **excluded** from the final summary
- `--measure M` – performs M captures that are included in the summary
- `--warmup-no-save 1` – avoids disk IO in warmup (recommended)

## Recommended measurement commands

### From a file

```bash
./grab_frames --in demo.mp4 --out shots --interval-ms 200 --warmup 2 --measure 10 --warmup-no-save 1
```

### From a UDP MPEG-TS stream

```bash
./file2udp --in demo.mp4 --out "udp://127.0.0.1:12345?pkt_size=1316" --loop
./grab_frames --in "udp://127.0.0.1:12345?fifo_size=5000000&overrun_nonfatal=1" --out shots_udp --interval-ms 200 --warmup 2 --measure 10 --warmup-no-save 1
```

## What is measured

Per measured capture (warmup excluded), we record:

- convert (`sws_scale`)
- encode (MJPEG)
- write (file IO)
- total (sum)

We print average/min/max for each stage.

## Tips to reduce noise

- Use `Release` builds.
- Prefer SSD output.
- If you only care about conversion+encoding cost, put output on a tmpfs/ramdisk or modify the code to skip write.
