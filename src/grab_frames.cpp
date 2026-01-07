#include "ffg_common.hpp"

#include <filesystem>
#include <iostream>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/time.h>
#include <libavutil/dict.h>
#include <libswscale/swscale.h>
}

struct Args {
  std::string in;
  std::filesystem::path out_dir;
  int interval_ms = 1000;
  int warmup = 2;
  int measure = 10;
  bool warmup_no_save = true;
  int mjpeg_q = 3; // 2..31 lower is better
  bool quiet = false;
  int log_level = AV_LOG_WARNING;
};

static void usage(const char* argv0) {
  std::cerr
      << "Usage: " << argv0
      << " --in <url|file> --out <dir> [--interval-ms N] [--warmup N] [--measure N]\n"
      << "       [--warmup-no-save 0|1] [--mjpeg-q 2..31] [--quiet] [--verbose]\n\n"
      << "Defaults: --interval-ms 1000 --warmup 2 --measure 10 --warmup-no-save 1 --mjpeg-q 3\n";
}

static bool parse_args(int argc, char** argv, Args& a) {
  for (int i = 1; i < argc; ++i) {
    std::string s = argv[i];
    auto need = [&](const char* name) -> const char* {
      if (i + 1 >= argc) {
        std::cerr << "Missing value for " << name << "\n";
        return nullptr;
      }
      return argv[++i];
    };

    if (s == "--in") {
      const char* v = need("--in");
      if (!v) return false;
      a.in = v;
    } else if (s == "--out") {
      const char* v = need("--out");
      if (!v) return false;
      a.out_dir = v;
    } else if (s == "--interval-ms") {
      const char* v = need("--interval-ms");
      if (!v) return false;
      a.interval_ms = std::stoi(v);
    } else if (s == "--warmup") {
      const char* v = need("--warmup");
      if (!v) return false;
      a.warmup = std::stoi(v);
    } else if (s == "--measure") {
      const char* v = need("--measure");
      if (!v) return false;
      a.measure = std::stoi(v);
    } else if (s == "--warmup-no-save") {
      const char* v = need("--warmup-no-save");
      if (!v) return false;
      a.warmup_no_save = (std::stoi(v) != 0);
    } else if (s == "--mjpeg-q") {
      const char* v = need("--mjpeg-q");
      if (!v) return false;
      a.mjpeg_q = std::stoi(v);
    } else if (s == "--quiet") {
      a.quiet = true;
    } else if (s == "--verbose") {
      a.log_level = AV_LOG_INFO;
    } else if (s == "--help" || s == "-h") {
      return false;
    } else {
      std::cerr << "Unknown arg: " << s << "\n";
      return false;
    }
  }

  if (a.in.empty() || a.out_dir.empty()) return false;
  if (a.interval_ms <= 0) a.interval_ms = 1000;
  if (a.warmup < 0) a.warmup = 0;
  if (a.measure < 1) a.measure = 1;
  if (a.mjpeg_q < 2) a.mjpeg_q = 2;
  if (a.mjpeg_q > 31) a.mjpeg_q = 31;
  return true;
}

static AVPixelFormat choose_mjpeg_pixfmt(const AVCodec* enc) {
  if (!enc || !enc->pix_fmts) return AV_PIX_FMT_YUVJ420P;
  // Prefer JPEG-range formats
  for (const AVPixelFormat* p = enc->pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
    if (*p == AV_PIX_FMT_YUVJ420P) return *p;
  }
  for (const AVPixelFormat* p = enc->pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
    if (*p == AV_PIX_FMT_YUVJ422P) return *p;
  }
  for (const AVPixelFormat* p = enc->pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
    if (*p == AV_PIX_FMT_YUV420P) return *p;
  }
  return enc->pix_fmts[0];
}

static bool write_file(const std::filesystem::path& path, const uint8_t* data, int size) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  FILE* f = std::fopen(path.string().c_str(), "wb");
  if (!f) return false;
  size_t n = std::fwrite(data, 1, static_cast<size_t>(size), f);
  std::fclose(f);
  return n == static_cast<size_t>(size);
}

int main(int argc, char** argv) {
  Args args;
  if (!parse_args(argc, argv, args)) {
    usage(argv[0]);
    return 2;
  }

  av_log_set_level(args.log_level);
  avformat_network_init();

  ffg::Timer t_total_init;
  ffg::Timer t;

  // ---------- open input ----------
  t.reset();
  AVFormatContext* fmt = nullptr;
  AVDictionary* in_opts = nullptr;
  // For live streams, FFmpeg defaults may be too "low latency" and won't wait for SPS/PPS,
  // causing width/height to be unknown. We bump probing a bit for robustness.
  if (args.in.rfind("udp://", 0) == 0) {
    av_dict_set(&in_opts, "probesize", "10000000", 0);       // 10MB
    av_dict_set(&in_opts, "analyzeduration", "2000000", 0); // 2s
  }
  int ret = avformat_open_input(&fmt, args.in.c_str(), nullptr, &in_opts);
  av_dict_free(&in_opts);
  double ms_open = t.ms();
  if (ret < 0) {
    std::cerr << "open_input failed: " << ffg::ff_err2str(ret) << "\n";
    return 1;
  }

  t.reset();
  ret = avformat_find_stream_info(fmt, nullptr);
  double ms_info = t.ms();
  if (ret < 0) {
    std::cerr << "find_stream_info failed: " << ffg::ff_err2str(ret) << "\n";
    avformat_close_input(&fmt);
    return 1;
  }

  int video_idx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (video_idx < 0) {
    std::cerr << "No video stream\n";
    avformat_close_input(&fmt);
    return 1;
  }

  AVStream* st = fmt->streams[video_idx];
  AVCodecParameters* par = st->codecpar;
  const AVCodec* dec = avcodec_find_decoder(par->codec_id);
  if (!dec) {
    std::cerr << "Decoder not found for codec_id=" << par->codec_id << "\n";
    avformat_close_input(&fmt);
    return 1;
  }

  t.reset();
  AVCodecContext* dec_ctx = avcodec_alloc_context3(dec);
  if (!dec_ctx) {
    std::cerr << "alloc decoder ctx failed\n";
    avformat_close_input(&fmt);
    return 1;
  }
  ret = avcodec_parameters_to_context(dec_ctx, par);
  if (ret < 0) {
    std::cerr << "parameters_to_context failed: " << ffg::ff_err2str(ret) << "\n";
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }
  ret = avcodec_open2(dec_ctx, dec, nullptr);
  double ms_dec_open = t.ms();
  if (ret < 0) {
    std::cerr << "decoder open failed: " << ffg::ff_err2str(ret) << "\n";
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }

  // We'll decode at least one frame to ensure width/height/pix_fmt are known.
  // This is important for live transport streams where stream_info may not
  // have enough data to populate codec parameters yet.
  int64_t packets = 0;
  int64_t decoded_frames = 0;

  AVFrame* frame = av_frame_alloc();
  AVPacket* pkt = av_packet_alloc();
  if (!frame || !pkt) {
    std::cerr << "frame/packet alloc failed\n";
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }

  t.reset();
  bool got_first = false;
  while (!got_first) {
    ret = av_read_frame(fmt, pkt);
    if (ret == AVERROR_EOF) break;
    if (ret < 0) {
      std::cerr << "read_frame (init) failed: " << ffg::ff_err2str(ret) << "\n";
      break;
    }
    ++packets;
    if (pkt->stream_index != video_idx) {
      av_packet_unref(pkt);
      continue;
    }

    int send_ret = avcodec_send_packet(dec_ctx, pkt);
    if (send_ret == AVERROR(EAGAIN)) {
      // Drain and retry once (rare, but avoids dropping the packet).
      while (avcodec_receive_frame(dec_ctx, frame) == 0) {
        ++decoded_frames;
        got_first = true;
        break;
      }
      send_ret = avcodec_send_packet(dec_ctx, pkt);
    }
    av_packet_unref(pkt);
    if (send_ret < 0 && send_ret != AVERROR(EAGAIN)) {
      std::cerr << "send_packet (init) failed: " << ffg::ff_err2str(send_ret) << "\n";
      break;
    }

    while ((ret = avcodec_receive_frame(dec_ctx, frame)) == 0) {
      ++decoded_frames;
      got_first = true;
      break;
    }
    if (ret != 0 && ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) {
      std::cerr << "receive_frame (init) failed: " << ffg::ff_err2str(ret) << "\n";
      break;
    }
  }
  double ms_first_frame = t.ms();
  if (!got_first) {
    std::cerr << "Failed to decode first frame (cannot determine width/height).\n";
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }

  const int src_w = frame->width;
  const int src_h = frame->height;
  const AVPixelFormat src_pix = static_cast<AVPixelFormat>(frame->format);
  av_frame_unref(frame); // we only needed it for format discovery

  // ---------- encoder (MJPEG) ----------
  t.reset();
  const AVCodec* enc = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
  if (!enc) {
    std::cerr << "MJPEG encoder not found\n";
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }

  AVCodecContext* enc_ctx = avcodec_alloc_context3(enc);
  if (!enc_ctx) {
    std::cerr << "alloc encoder ctx failed\n";
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }

  AVPixelFormat enc_pix = choose_mjpeg_pixfmt(enc);
  enc_ctx->width = src_w;
  enc_ctx->height = src_h;
  enc_ctx->pix_fmt = enc_pix;
  enc_ctx->time_base = AVRational{1, 25};
  // quality: lower is better
  enc_ctx->flags |= AV_CODEC_FLAG_QSCALE;
  enc_ctx->global_quality = FF_QP2LAMBDA * args.mjpeg_q;

  ret = avcodec_open2(enc_ctx, enc, nullptr);
  double ms_enc_open = t.ms();
  if (ret < 0) {
    std::cerr << "encoder open failed: " << ffg::ff_err2str(ret) << "\n";
    avcodec_free_context(&enc_ctx);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }

  // ---------- sws + frames ----------
  t.reset();
  SwsContext* sws = sws_getContext(src_w,
                                   src_h,
                                   src_pix,
                                   enc_ctx->width,
                                   enc_ctx->height,
                                   enc_ctx->pix_fmt,
                                   SWS_BILINEAR,
                                   nullptr,
                                   nullptr,
                                   nullptr);
  if (!sws) {
    std::cerr << "sws_getContext failed\n";
    avcodec_free_context(&enc_ctx);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }
  AVFrame* yuv = av_frame_alloc();
  if (!yuv) {
    std::cerr << "frame_alloc failed\n";
    av_frame_free(&yuv);
    sws_freeContext(sws);
    avcodec_free_context(&enc_ctx);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }

  yuv->format = enc_ctx->pix_fmt;
  yuv->width = enc_ctx->width;
  yuv->height = enc_ctx->height;
  ret = av_frame_get_buffer(yuv, 32);
  if (ret < 0) {
    std::cerr << "frame_get_buffer failed: " << ffg::ff_err2str(ret) << "\n";
    av_frame_free(&yuv);
    sws_freeContext(sws);
    avcodec_free_context(&enc_ctx);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }
  double ms_sws = t.ms();

  double ms_init_total = t_total_init.ms();

  std::cerr << "Init timings (ms): open_input=" << ms_open
            << ", stream_info=" << ms_info
            << ", dec_open=" << ms_dec_open
            << ", first_frame=" << ms_first_frame
            << ", enc_open=" << ms_enc_open
            << ", sws+buffers=" << ms_sws
            << ", total=" << ms_init_total << "\n";

  // ---------- main loop ----------
  const int target_total = args.warmup + args.measure;
  int captures_done = 0;
  int warmup_done = 0;
  int measured_done = 0;
  int seq = 0;

  ffg::Stats s_convert, s_encode, s_write, s_total;

  int64_t next_capture_us = AV_NOPTS_VALUE;
  const int64_t interval_us = static_cast<int64_t>(args.interval_ms) * 1000;

  AVPacket* outpkt = av_packet_alloc();
  if (!outpkt) {
    std::cerr << "packet_alloc failed\n";
    av_packet_free(&outpkt);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    av_frame_free(&yuv);
    sws_freeContext(sws);
    avcodec_free_context(&enc_ctx);
    avcodec_free_context(&dec_ctx);
    avformat_close_input(&fmt);
    return 1;
  }

  while (captures_done < target_total) {
    ret = av_read_frame(fmt, pkt);
    if (ret == AVERROR_EOF) {
      // flush decoder
      avcodec_send_packet(dec_ctx, nullptr);
      while (avcodec_receive_frame(dec_ctx, frame) == 0) {
        ++decoded_frames;
      }
      break;
    }
    if (ret < 0) {
      std::cerr << "read_frame failed: " << ffg::ff_err2str(ret) << "\n";
      break;
    }
    ++packets;

    if (pkt->stream_index != video_idx) {
      av_packet_unref(pkt);
      continue;
    }

    ret = avcodec_send_packet(dec_ctx, pkt);
    av_packet_unref(pkt);
    if (ret < 0) {
      std::cerr << "send_packet failed: " << ffg::ff_err2str(ret) << "\n";
      break;
    }

    while ((ret = avcodec_receive_frame(dec_ctx, frame)) == 0) {
      ++decoded_frames;

      int64_t ts = frame->best_effort_timestamp;
      int64_t frame_us;
      if (ts != AV_NOPTS_VALUE) {
        frame_us = av_rescale_q(ts, st->time_base, AVRational{1, 1000000});
      } else {
        // fallback to wall clock
        frame_us = av_gettime_relative();
      }

      if (next_capture_us == AV_NOPTS_VALUE) {
        next_capture_us = frame_us;
      }

      if (frame_us + 500 /*tolerance*/ < next_capture_us) {
        continue;
      }
      if (frame_us < next_capture_us) {
        continue;
      }

      // It is time to capture.
      next_capture_us += interval_us;

      // Make sure yuv has writable buffer.
      ret = av_frame_make_writable(yuv);
      if (ret < 0) {
        std::cerr << "frame_make_writable failed: " << ffg::ff_err2str(ret) << "\n";
        break;
      }

      ffg::Timer tt;
      // convert
      sws_scale(sws,
                frame->data,
                frame->linesize,
                0,
                frame->height,
                yuv->data,
                yuv->linesize);
      double ms_convert = tt.ms();

      // encode
      tt.reset();
      av_packet_unref(outpkt);
      ret = avcodec_send_frame(enc_ctx, yuv);
      if (ret < 0) {
        std::cerr << "send_frame failed: " << ffg::ff_err2str(ret) << "\n";
        break;
      }
      ret = avcodec_receive_packet(enc_ctx, outpkt);
      if (ret < 0) {
        std::cerr << "receive_packet failed: " << ffg::ff_err2str(ret) << "\n";
        break;
      }
      double ms_encode = tt.ms();

      // write
      tt.reset();
      bool do_save = true;
      bool is_warmup = (warmup_done < args.warmup);
      if (is_warmup && args.warmup_no_save) {
        do_save = false;
      }

      std::filesystem::path out_path;
      if (do_save) {
        out_path = ffg::make_image_path(args.out_dir, "shot", ++seq, ts, "jpg");
        bool ok = write_file(out_path, outpkt->data, outpkt->size);
        if (!ok) {
          std::cerr << "write_file failed: " << out_path << "\n";
          break;
        }
      }
      double ms_write = tt.ms();

      double ms_total = ms_convert + ms_encode + ms_write;

      captures_done++;
      if (is_warmup) {
        warmup_done++;
        if (!args.quiet) {
          std::cerr << "[W" << warmup_done << "/" << args.warmup
                    << "] convert=" << ms_convert << "ms encode=" << ms_encode
                    << "ms write=" << ms_write << "ms total=" << ms_total
                    << "ms" << (do_save ? (" saved=" + out_path.string()) : " (no-save)")
                    << "\n";
        }
      } else {
        measured_done++;
        s_convert.add(ms_convert);
        s_encode.add(ms_encode);
        s_write.add(ms_write);
        s_total.add(ms_total);
        if (!args.quiet) {
          std::cerr << "[M" << measured_done << "/" << args.measure
                    << "] convert=" << ms_convert << "ms encode=" << ms_encode
                    << "ms write=" << ms_write << "ms total=" << ms_total
                    << "ms" << (do_save ? (" saved=" + out_path.string()) : "")
                    << "\n";
        }
      }

      av_packet_unref(outpkt);
      if (captures_done >= target_total) break;
    }

    if (ret != 0 && ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) {
      std::cerr << "receive_frame error: " << ffg::ff_err2str(ret) << "\n";
      break;
    }
  }

  std::cerr << "\nSummary (exclude warmup):\n";
  std::cerr << "  convert (ms) avg=" << s_convert.avg() << " min=" << s_convert.min()
            << " max=" << s_convert.max() << " n=" << s_convert.count() << "\n";
  std::cerr << "  encode  (ms) avg=" << s_encode.avg() << " min=" << s_encode.min()
            << " max=" << s_encode.max() << " n=" << s_encode.count() << "\n";
  std::cerr << "  write   (ms) avg=" << s_write.avg() << " min=" << s_write.min()
            << " max=" << s_write.max() << " n=" << s_write.count() << "\n";
  std::cerr << "  total   (ms) avg=" << s_total.avg() << " min=" << s_total.min()
            << " max=" << s_total.max() << " n=" << s_total.count() << "\n";

  std::cerr << "\nDone. Saved " << measured_done << " images (warmup=" << warmup_done
            << ", warmup-no-save=" << (args.warmup_no_save ? "ON" : "OFF") << ")\n";
  std::cerr << "Video packets=" << packets << ", decoded_frames=" << decoded_frames << "\n";

  av_packet_free(&pkt);
  av_packet_free(&outpkt);
  av_frame_free(&frame);
  av_frame_free(&yuv);
  sws_freeContext(sws);
  avcodec_free_context(&enc_ctx);
  avcodec_free_context(&dec_ctx);
  avformat_close_input(&fmt);
  return 0;
}
