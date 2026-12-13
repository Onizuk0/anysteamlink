#pragma once
#include "video/pipeline.hpp"
#include <atomic>
#include <string>
#include <vector>

struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;

namespace asl {

class FFmpegEncoder : public IVideoEncoder {
public:
    FFmpegEncoder() = default;
    ~FFmpegEncoder() override { shutdown(); }

    static std::string hardware_encoder(CodecPref codec);
    static bool is_codec_available(CodecPref codec, const EncoderOptions& options);
    bool init(CodecPref codec, int w, int h, FrameRate fps, int bitrate_kbps,
                      EncodeQuality q, LatencyMode lat, const EncoderOptions& options) override;
    bool set_bitrate(int kbps) override;
    void request_keyframe() override { force_idr_.store(true); }
    bool encode(const CapturedFrame& in, EncodedPacket& out) override;
    void shutdown() override;

    const std::string& encoder_name() const override { return name_; }

private:
    bool hardware_only_ = false;
    AVCodecContext* ctx_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVPacket* pkt_ = nullptr;
    SwsContext* sws_ = nullptr;
    int w_ = 0, h_ = 0, sws_w_ = 0, sws_h_ = 0;
    int64_t pts_ = 0;
    CaptureFormat sws_input_ = CaptureFormat::Rgba8;
    std::string name_;
    CodecPref codec_{};
    FrameRate fps_{};
    EncodeQuality quality_{};
    LatencyMode latency_{};
    EncoderOptions options_{};
    std::atomic<bool> force_idr_{true};
};

} // namespace asl
