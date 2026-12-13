#pragma once

#include "protocol/discovery_server.hpp"
#include "protobuf/remoteplay.pb-c.h"
#include <span>

namespace asl {
struct VideoProfile {
    CodecPref codec;
    EStreamVideoCodec wire_codec;
    int width, height;
    FrameRate fps;
    EncodeQuality quality;
    EncoderOptions encoder;
    int min_kbps, initial_kbps, max_kbps;
    bool adaptive;
};

using CodecProbe = bool (*)(CodecPref, const EncoderOptions&);
std::vector<EStreamVideoCodec> advertise_video(const VideoSettings&, CodecProbe);
// In preference order. Each candidate has its own decoder limits.
std::vector<VideoProfile> negotiate_video(const VideoSettings&, const IncomingStreamSession&,
                                          std::span<const EStreamVideoCodec>, const CNegotiationSetConfigMsg&);

class BitrateController {
  public:
    BitrateController(const VideoProfile& profile, uint64_t now)
        : profile_(profile), target_(profile.initial_kbps), next_increase_(now + 2000) {}
    int target() const { return target_; }
    int update(uint64_t now, bool loss);

  private:
    VideoProfile profile_;
    int target_;
    uint64_t next_increase_, next_decrease_ = 0;
};
} // namespace asl
