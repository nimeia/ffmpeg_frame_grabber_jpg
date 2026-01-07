#include "ffg_common.hpp"

#include <atomic>
#include <csignal>
#include <iostream>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
#include <libavutil/time.h>
}

static std::atomic<bool> g_stop{false};

static void on_signal(int) { g_stop = true; }

struct Args {
  std::string in;
  std::string out;
  bool loop = false;
  bool realtime = true;
};

static void usage(const char* argv0) {
  std::cerr
      << "Usage: " << argv0
      << " --in <file> --out <url> [--loop] [--no-realtime]\n\n"
      << "Example:\n  " << argv0
      << " --in demo.mp4 --out \"udp://127.0.0.1:1234?pkt_size=1316\" --loop\n";
}

static bool parse_args(int argc, char** argv, Args& a) {
  for (int i = 1; i < argc; ++i) {
    std::string s = argv[i];
    if (s == "--in" && i + 1 < argc) {
      a.in = argv[++i];
    } else if (s == "--out" && i + 1 < argc) {
      a.out = argv[++i];
    } else if (s == "--loop") {
      a.loop = true;
    } else if (s == "--no-realtime") {
      a.realtime = false;
    } else if (s == "--help" || s == "-h") {
      return false;
    } else {
      std::cerr << "Unknown arg: " << s << "\n";
      return false;
    }
  }
  return !(a.in.empty() || a.out.empty());
}

static AVBSFContext* try_init_bsf(const char* name,
                                 const AVCodecParameters* inpar,
                                 AVRational in_time_base) {
  const AVBitStreamFilter* bsf = av_bsf_get_by_name(name);
  if (!bsf) return nullptr;

  AVBSFContext* bsf_ctx = nullptr;
  if (av_bsf_alloc(bsf, &bsf_ctx) < 0) return nullptr;

  if (avcodec_parameters_copy(bsf_ctx->par_in, inpar) < 0) {
    av_bsf_free(&bsf_ctx);
    return nullptr;
  }
  bsf_ctx->time_base_in = in_time_base;

  if (av_bsf_init(bsf_ctx) < 0) {
    av_bsf_free(&bsf_ctx);
    return nullptr;
  }
  return bsf_ctx;
}

// Create a bitstream-filter chain from a string like:
//   "h264_mp4toannexb,dump_extra=freq=all"
// Returns nullptr on failure.
static AVBSFContext* try_init_bsf_chain(const std::string& chain,
                                       const AVCodecParameters* inpar,
                                       AVRational in_time_base) {
  AVBSFContext* bsf_ctx = nullptr;
  int ret = av_bsf_list_parse_str(chain.c_str(), &bsf_ctx);
  if (ret < 0 || !bsf_ctx) return nullptr;

  if (avcodec_parameters_copy(bsf_ctx->par_in, inpar) < 0) {
    av_bsf_free(&bsf_ctx);
    return nullptr;
  }
  bsf_ctx->time_base_in = in_time_base;

  ret = av_bsf_init(bsf_ctx);
  if (ret < 0) {
    av_bsf_free(&bsf_ctx);
    return nullptr;
  }
  return bsf_ctx;
}

static inline int64_t clamp_monotonic(int64_t v, int64_t& last) {
  if (v == AV_NOPTS_VALUE) return v;
  if (last != AV_NOPTS_VALUE && v <= last) {
    v = last + 1;
  }
  last = v;
  return v;
}

int main(int argc, char** argv) {
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  Args args;
  if (!parse_args(argc, argv, args)) {
    usage(argv[0]);
    return 2;
  }

  av_log_set_level(AV_LOG_WARNING);

  AVFormatContext* ifmt = nullptr;
  int ret = avformat_open_input(&ifmt, args.in.c_str(), nullptr, nullptr);
  if (ret < 0) {
    std::cerr << "open_input failed: " << ffg::ff_err2str(ret) << "\n";
    return 1;
  }

  ret = avformat_find_stream_info(ifmt, nullptr);
  if (ret < 0) {
    std::cerr << "find_stream_info failed: " << ffg::ff_err2str(ret) << "\n";
    avformat_close_input(&ifmt);
    return 1;
  }

  int video_idx = av_find_best_stream(ifmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (video_idx < 0) {
    std::cerr << "No video stream in input\n";
    avformat_close_input(&ifmt);
    return 1;
  }

  const AVStream* in_st = ifmt->streams[video_idx];
  const AVCodecParameters* inpar = in_st->codecpar;

  AVFormatContext* ofmt = nullptr;
  ret = avformat_alloc_output_context2(&ofmt, nullptr, "mpegts", args.out.c_str());
  if (ret < 0 || !ofmt) {
    std::cerr << "alloc_output_context2 failed: " << ffg::ff_err2str(ret) << "\n";
    avformat_close_input(&ifmt);
    return 1;
  }

  AVStream* out_st = avformat_new_stream(ofmt, nullptr);
  if (!out_st) {
    std::cerr << "new_stream failed\n";
    avformat_free_context(ofmt);
    avformat_close_input(&ifmt);
    return 1;
  }

  ret = avcodec_parameters_copy(out_st->codecpar, inpar);
  if (ret < 0) {
    std::cerr << "codecpar_copy failed: " << ffg::ff_err2str(ret) << "\n";
    avformat_free_context(ofmt);
    avformat_close_input(&ifmt);
    return 1;
  }

  // MPEG-TS wants global header off; keep codecpar as-is.
  out_st->time_base = in_st->time_base;

  if (!(ofmt->oformat->flags & AVFMT_NOFILE)) {
    ret = avio_open(&ofmt->pb, args.out.c_str(), AVIO_FLAG_WRITE);
    if (ret < 0) {
      std::cerr << "avio_open failed: " << ffg::ff_err2str(ret) << "\n";
      avformat_free_context(ofmt);
      avformat_close_input(&ifmt);
      return 1;
    }
  }

  // Improve "late join" behavior for UDP receivers by periodically re-emitting PAT/PMT.
  // Note: these options must be set before avformat_write_header().
  if (ofmt->priv_data) {
    // Reemit PAT/PMT frequently. This helps receivers that start after the streamer.
    // (Equivalent to: -mpegts_flags +resend_headers+pat_pmt_at_frames)
    av_opt_set(ofmt->priv_data, "mpegts_flags", "resend_headers+pat_pmt_at_frames", 0);
  }

  ret = avformat_write_header(ofmt, nullptr);
  if (ret < 0) {
    std::cerr << "write_header failed: " << ffg::ff_err2str(ret) << "\n";
    if (!(ofmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&ofmt->pb);
    avformat_free_context(ofmt);
    avformat_close_input(&ifmt);
    return 1;
  }

  // Optional bitstream filter chain:
  // 1) MP4(H.264/HEVC) -> AnnexB (needed for MPEG-TS)
  // 2) dump_extra on all frames (repeat SPS/PPS/VPS so late-join decoders can recover,
  //    and so demuxers can parse width/height quickly)
  AVBSFContext* bsf_ctx = nullptr;
  if (inpar->codec_id == AV_CODEC_ID_H264) {
    bsf_ctx = try_init_bsf_chain("h264_mp4toannexb,dump_extra=freq=all", inpar, in_st->time_base);
    if (!bsf_ctx) bsf_ctx = try_init_bsf("h264_mp4toannexb", inpar, in_st->time_base);
  } else if (inpar->codec_id == AV_CODEC_ID_HEVC) {
    bsf_ctx = try_init_bsf_chain("hevc_mp4toannexb,dump_extra=freq=all", inpar, in_st->time_base);
    if (!bsf_ctx) bsf_ctx = try_init_bsf("hevc_mp4toannexb", inpar, in_st->time_base);
  }

  std::cerr << "Streaming: " << args.in << " -> " << args.out
            << " (loop=" << (args.loop ? "ON" : "OFF")
            << ", realtime=" << (args.realtime ? "ON" : "OFF") << ")\n";

  int64_t first_pts = AV_NOPTS_VALUE;
  int64_t base_wall_us = av_gettime_relative();

  // Keep output timestamps monotonic across --loop cycles.
  int64_t out_offset = 0;              // in out_st->time_base units
  int64_t last_out_dts = AV_NOPTS_VALUE;
  int64_t last_out_pts = AV_NOPTS_VALUE;

  AVPacket* pkt = av_packet_alloc();
  AVPacket* fpkt = av_packet_alloc();
  if (!pkt || !fpkt) {
    std::cerr << "alloc packet failed\n";
    if (bsf_ctx) av_bsf_free(&bsf_ctx);
    av_packet_free(&pkt);
    av_packet_free(&fpkt);
    if (!(ofmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&ofmt->pb);
    avformat_free_context(ofmt);
    avformat_close_input(&ifmt);
    return 1;
  }

  while (!g_stop) {
    ret = av_read_frame(ifmt, pkt);
    if (ret == AVERROR_EOF) {
      if (!args.loop) break;
      // Seek to start and reset pacing.
      av_seek_frame(ifmt, video_idx, 0, AVSEEK_FLAG_BACKWARD);
      first_pts = AV_NOPTS_VALUE;
      base_wall_us = av_gettime_relative();
      // Next cycle: ensure timestamps are strictly increasing.
      if (last_out_dts != AV_NOPTS_VALUE) {
        out_offset = last_out_dts + 1;
      }
      av_packet_unref(pkt);
      continue;
    }
    if (ret < 0) {
      std::cerr << "read_frame failed: " << ffg::ff_err2str(ret) << "\n";
      break;
    }

    if (pkt->stream_index != video_idx) {
      av_packet_unref(pkt);
      continue;
    }

    // Pace according to PTS (if available)
    if (args.realtime && pkt->pts != AV_NOPTS_VALUE) {
      if (first_pts == AV_NOPTS_VALUE) first_pts = pkt->pts;
      AVRational tb = in_st->time_base;
      int64_t rel_us = av_rescale_q(pkt->pts - first_pts, tb, AVRational{1, 1000000});
      int64_t want = base_wall_us + rel_us;
      int64_t now = av_gettime_relative();
      if (want > now) {
        av_usleep(static_cast<unsigned>(want - now));
      }
    }

    // Apply BSF if enabled.
    if (bsf_ctx) {
      ret = av_bsf_send_packet(bsf_ctx, pkt);
      av_packet_unref(pkt);
      if (ret < 0) {
        std::cerr << "bsf_send_packet failed: " << ffg::ff_err2str(ret) << "\n";
        break;
      }
      while ((ret = av_bsf_receive_packet(bsf_ctx, fpkt)) == 0) {
        fpkt->stream_index = 0;
        av_packet_rescale_ts(fpkt, in_st->time_base, out_st->time_base);

        // Apply loop offset and enforce monotonic DTS/PTS.
        if (fpkt->dts != AV_NOPTS_VALUE) fpkt->dts += out_offset;
        if (fpkt->pts != AV_NOPTS_VALUE) fpkt->pts += out_offset;
        fpkt->dts = clamp_monotonic(fpkt->dts, last_out_dts);
        if (fpkt->pts != AV_NOPTS_VALUE) {
          // Keep PTS monotonic too, and never smaller than DTS.
          fpkt->pts = clamp_monotonic(fpkt->pts, last_out_pts);
          if (fpkt->dts != AV_NOPTS_VALUE && fpkt->pts < fpkt->dts) fpkt->pts = fpkt->dts;
        }

        int wr = av_interleaved_write_frame(ofmt, fpkt);
        av_packet_unref(fpkt);
        if (wr < 0) {
          std::cerr << "write_frame failed: " << ffg::ff_err2str(wr) << "\n";
          g_stop = true;
          break;
        }
      }
      if (ret != AVERROR(EAGAIN) && ret != AVERROR_EOF && ret < 0) {
        std::cerr << "bsf_receive_packet failed: " << ffg::ff_err2str(ret) << "\n";
        break;
      }
    } else {
      pkt->stream_index = 0;
      av_packet_rescale_ts(pkt, in_st->time_base, out_st->time_base);

      if (pkt->dts != AV_NOPTS_VALUE) pkt->dts += out_offset;
      if (pkt->pts != AV_NOPTS_VALUE) pkt->pts += out_offset;
      pkt->dts = clamp_monotonic(pkt->dts, last_out_dts);
      if (pkt->pts != AV_NOPTS_VALUE) {
        pkt->pts = clamp_monotonic(pkt->pts, last_out_pts);
        if (pkt->dts != AV_NOPTS_VALUE && pkt->pts < pkt->dts) pkt->pts = pkt->dts;
      }

      int wr = av_interleaved_write_frame(ofmt, pkt);
      av_packet_unref(pkt);
      if (wr < 0) {
        std::cerr << "write_frame failed: " << ffg::ff_err2str(wr) << "\n";
        break;
      }
    }
  }

  av_write_trailer(ofmt);

  if (bsf_ctx) av_bsf_free(&bsf_ctx);
  av_packet_free(&pkt);
  av_packet_free(&fpkt);

  if (!(ofmt->oformat->flags & AVFMT_NOFILE)) avio_closep(&ofmt->pb);
  avformat_free_context(ofmt);
  avformat_close_input(&ifmt);

  std::cerr << "Stopped.\n";
  return 0;
}
