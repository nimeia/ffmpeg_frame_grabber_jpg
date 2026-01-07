# Demo test report

This folder contains logs from running the tools against `demo.mp4`.

## File input

Command:

```bash
./build/grab_frames --in /mnt/data/demo.mp4 --out /mnt/data/testshots_file3 --interval-ms 200 --warmup 2 --measure 10 --warmup-no-save 1 --quiet
```

Log: `demo_file_run.log`

## UDP stream input

Terminal A (streamer):

```bash
./build/file2udp --in /mnt/data/demo.mp4 --out "udp://127.0.0.1:12345?pkt_size=1316" --loop
```

Terminal B (grabber):

```bash
./build/grab_frames --in "udp://127.0.0.1:12345?fifo_size=5000000&overrun_nonfatal=1" --out /mnt/data/testshots_stream4 --interval-ms 200 --warmup 2 --measure 10 --warmup-no-save 1 --quiet
```

Logs:

- `demo_udp_streamer.log`
- `demo_udp_grab_run.log`
