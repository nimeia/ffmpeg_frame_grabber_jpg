# Design notes

This is intentionally a small, readable FFmpeg C++ demo rather than a full framework.

## grab_frames pipeline

1. `avformat_open_input` + `avformat_find_stream_info`
2. Select the best video stream via `av_find_best_stream`
3. Create and open the decoder (`avcodec_*`)
4. Decode **one** frame during init to lock in:
   - width / height
   - pixel format
   (important for live streams where codec params may be unknown until SPS/PPS arrives)
5. Create MJPEG encoder context (quality via `qscale`)
6. Create `SwsContext` (`sws_getContext`) to convert decoded frames into the encoder pix_fmt
7. For each decoded frame:
   - compute a timestamp in microseconds
   - when `>= next_capture`, convert + encode + write

## Warmup/measure

`warmup` captures run the exact same path as measured captures, but:

- they are excluded from the final stats
- optionally, they can skip writing to disk

This reduces the impact of one-time init effects.

## file2udp

`file2udp` is a minimal remuxer:

- input: local file (e.g. MP4)
- output: UDP MPEG-TS (`udp://host:port`)

For H.264/HEVC in MP4, it uses bitstream filters:

- `*_mp4toannexb` – required for MPEG-TS
- `dump_extra=freq=all` – repeats SPS/PPS/VPS so late-join receivers can decode and probing can discover width/height quickly

When `--loop` is enabled, the tool offsets timestamps at each loop boundary to keep the MPEG-TS muxer happy (monotonic DTS).
