#pragma once
#include "core/config.hpp"
#include "protocol/discovery_server.hpp"
#include "video/pipeline.hpp"
#include "protocol/negotiation.hpp"
#include "protocol/transport.hpp"
#include <memory>
#include "input/remote_input.hpp"
#include "audio/audio.hpp"
#include "audio/remote_microphone.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <map>
#include <thread>

namespace asl {

class UdpSession {
public:
    UdpSession(HostConfig& cfg, std::mutex& cfg_mtx, IScreenCapture* cap = nullptr,
               InputSink* sink = nullptr, AudioSource audio = {});
    ~UdpSession();

    bool start(const IncomingStreamSession& req, uint16_t& out_bound_port);
    void stop();
    void disconnect() { running_ = false; }
    // Called under cfg_mtx_ when the host saves more restrictive settings.
    void restrict_input(bool allow_input, bool allow_gamepad) {
        if (!allow_input) input_revoked_ = true;
        if (!allow_gamepad) gamepad_revoked_ = true;
    }
    void revoke(uint64_t id);
    bool cancel_pending(uint64_t id);
    void set_on_pad(std::function<void(uint16_t)> cb) { on_pad_ = std::move(cb); }
    void set_on_streaming(std::function<void(bool)> cb) { on_streaming_ = std::move(cb); }
    enum class Status { Ready, Connecting, Streaming, CodecsDisabled, NoCommonCodec, CaptureStopped,
                        CaptureError, EncoderError, SocketError, AuthError, ProtocolError, TimedOut };
    Status status() const;
    bool is_active() const { return running_.load(); }
    void set_on_disconnected(std::function<void()> cb) { on_disc_ = std::move(cb); }

private:
    void stop_locked();
    void recv_loop();
    void video_loop(std::unique_ptr<IVideoEncoder> enc, VideoProfile profile);
    void send_bitrate(int kbps);
    void net_test_loop();
    void audio_loop();
    void send_hid(const CHIDMessageToRemote& cmd);

    bool send_raw(uint8_t type, uint8_t ch, int16_t frag, uint16_t pkt_id, const uint8_t* body, size_t len,
                  uint8_t retry = 0, const sockaddr_in* probe = nullptr);
    void retry_control(std::span<const uint16_t> missing = {});
    void repair_media(uint8_t ch, uint16_t base, std::span<const uint8_t> feedback);
    void receive_control(uint8_t type, int16_t fragment, std::span<const uint8_t> body);
    void send_control(uint8_t msg_type, const uint8_t* pb, size_t len);
    void send_ack(uint8_t ch, uint16_t pkt_id, uint32_t orig_ts);
    void handle_control(const uint8_t* payload, size_t len);
    bool send_video_frame(const uint8_t* annexb, size_t len, bool keyframe);
    bool send_pyrowave_frame(const EncodedPacket& ep);

    void fail(Status reason);
    std::atomic<Status> outcome_{Status::Ready};
    std::atomic<bool> sending_video_{false};

    HostConfig& cfg_;
    IScreenCapture* cap_ = nullptr;
    InputSink* input_sink_;
    std::unique_ptr<RemoteInput> input_;
    std::atomic<bool> input_revoked_{false}, gamepad_revoked_{false};
    std::vector<uint8_t> early_hid_list_;
    bool enable_hid_ = false, enable_touch_ = false;
    std::function<void(uint16_t)> on_pad_;
    AudioSource audio_;
    AudioFormat audio_format_;
    RemoteMicrophone microphone_;
    std::string microphone_sink_;
    bool allow_hdr_ = true;
    std::thread audio_thread_;
    std::mutex& cfg_mtx_;
    IncomingStreamSession info_{};
    Socket sock_ = -1;
    uint16_t port_ = 0;
    std::mutex lifecycle_;
    bool handshaken_ = false, authenticated_ = false, configured_ = false;
    uint64_t recv_enc_seq_ = 0, last_verified_ms_ = 0;
    std::function<void(bool)> on_streaming_;

    uint8_t host_conn_id_ = 42;
    uint8_t client_conn_id_ = 0;
    bool has_crc_ = true;
    sockaddr_in peer_{};
    bool peer_ready_ = false;
    bool streaming_ = false;
    bool net_test_started_ = false;

    std::mutex send_mtx_;
    std::vector<uint8_t> datagram_, video_frame_;
    MediaHistory video_history_{1024, 45}, audio_history_{64, 25};
    FecGroup fec_group_;
    bool fec_enabled_ = false;
    uint64_t burst_start_ = 0;
    size_t burst_count_ = 0, repairs_ = 0, control_retries_ = 0, send_errors_ = 0;
    struct QueuedControl {
        uint8_t type;
        int16_t fragment;
        std::vector<uint8_t> body;
    };
    std::map<uint16_t, QueuedControl> reordered_;
    struct PendingControl {
        std::vector<uint8_t> wire;
        uint64_t sent_ms, next_ms;
        uint8_t retries = 0;
    };
    std::mutex control_mtx_;
    std::map<uint16_t, PendingControl> pending_control_;
    uint16_t ctrl_pkt_id_ = 0;
    uint16_t expected_ctrl_rx_id_ = 0;
    uint64_t send_enc_seq_ = 0;
    std::vector<uint8_t> ctrl_frag_buf_;
    int ctrl_frag_remain_ = 0;
    uint16_t video_pkt_id_ = 1;
    uint16_t video_frame_id_ = 1;
    uint16_t video_seq_ = 0;

    VideoSettings video_settings_;
    std::vector<EStreamVideoCodec> offer_;
    std::unique_ptr<IVideoEncoder> prepared_;
    VideoProfile profile_{};
    std::atomic<Viewport> viewport_{};
    std::atomic<bool> keyframe_req_{true}, loss_pending_{false};

    std::atomic<bool> running_{false}, awaiting_connect_{false};
    std::thread recv_thread_, media_thread_;
    std::function<void()> on_disc_;
};

} // namespace asl
