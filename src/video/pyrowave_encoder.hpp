#pragma once
#include "video/pipeline.hpp"
#include <memory>
#include <string>
#include <vector>

struct SwsContext;
struct pyrowave_device_opaque;
struct pyrowave_encoder_opaque;

namespace asl {

class PyrowaveEncoder : public IVideoEncoder {
public:
    PyrowaveEncoder() = default;
    ~PyrowaveEncoder() override { shutdown(); }

    static bool is_available(const EncoderOptions& options);

    bool init(CodecPref codec, int w, int h, FrameRate fps, int bitrate_kbps,
              EncodeQuality q, LatencyMode lat, const EncoderOptions& options) override;
    bool set_bitrate(int kbps) override;
    void request_keyframe() override {}
    bool encode(const CapturedFrame& in, EncodedPacket& out) override;
    void shutdown() override;
    const std::string& encoder_name() const override { return name_; }

private:
    size_t compute_frame_budget(int bitrate_kbps) const;

    pyrowave_device_opaque* device_ = nullptr;
    pyrowave_encoder_opaque* encoder_ = nullptr;
    SwsContext* sws_ = nullptr;
    int w_ = 0, h_ = 0, sws_w_ = 0, sws_h_ = 0;
    bool yuv444_ = false;
    FrameRate fps_{60, 1};
    size_t frame_bytes_ = 0;
    std::string name_;
    std::vector<uint8_t> y_plane_, u_plane_, v_plane_;
    std::vector<uint8_t> bitstream_;
};

bool is_video_codec_available(CodecPref codec, const EncoderOptions& options);
std::unique_ptr<IVideoEncoder> create_video_encoder(CodecPref codec);

} // namespace asl
