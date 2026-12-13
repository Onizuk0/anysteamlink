#include "protocol/udp_session.hpp"
#include "video/pyrowave_encoder.hpp"
#include "video/ffmpeg_encoder.hpp"
#include "protocol/auth.hpp"

#ifndef _WIN32
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

extern "C" {
#include <stdbool.h>
#include "protobuf/remoteplay.pb-c.h"
#include "protobuf/pb_utils.h"
#include "crc32c.h"
#include "crypto.h"
#include <mbedtls/md.h>
}

namespace asl {
namespace {

uint32_t stream_ts() {
#ifdef _WIN32
    const auto elapsed=std::chrono::steady_clock::now().time_since_epoch();
    return uint32_t(std::chrono::duration_cast<std::chrono::duration<int64_t,std::ratio<1,65536>>>(elapsed).count());
#else
    timespec tp{};
    clock_gettime(CLOCK_MONOTONIC, &tp);
    return static_cast<uint32_t>(tp.tv_sec * 65536ULL + (static_cast<uint64_t>(tp.tv_nsec) * 65536ULL) / 1000000000ULL);
#endif
}

uint64_t now_ms() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

void put_u16(uint8_t* p, uint16_t v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
void put_u32(uint8_t* p, uint32_t v) {
    p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
}
uint16_t get_u16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t get_u32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

std::vector<uint8_t> pack_pb(const ProtobufCMessage* m) {
    size_t n = protobuf_c_message_get_packed_size(m);
    std::vector<uint8_t> out(n);
    protobuf_c_message_pack(m, out.data());
    return out;
}

// A path MTU probe may precede Connect and use an independent UDP socket.
// Lengths in both protobuf fields exclude the trailing CRC32C.
std::vector<uint8_t> ping_response(const uint8_t* body, size_t len) {
    if (len < 5 || body[0] != k_EStreamDiscoveryPingRequest) return {};
    const auto size = get_u32(body + 1);
    if (size > len - 5) return {};
    auto* request = cdiscovery_ping_request__unpack(nullptr, size, body + 5);
    if (!request) return {};
    CDiscoveryPingResponse response = CDISCOVERY_PING_RESPONSE__INIT;
    response.has_sequence = true;
    response.sequence = request->sequence;
    response.has_packet_size_received = true;
    response.packet_size_received = static_cast<uint32_t>(13 + len);
    constexpr size_t max_size = 1500 - 20 - 8 - 4; // IPv4, UDP, CRC32C
    const auto target = std::min<size_t>(request->packet_size_requested, max_size);
    cdiscovery_ping_request__free_unpacked(request, nullptr);

    const auto packed = cdiscovery_ping_response__get_packed_size(&response);
    std::vector<uint8_t> out(std::max(13 + 5 + packed, target) - 13, 0xfe);
    out[0] = k_EStreamDiscoveryPingResponse;
    put_u32(out.data() + 1, static_cast<uint32_t>(packed));
    cdiscovery_ping_response__pack(&response, out.data() + 5);
    return out;
}

} // namespace

UdpSession::UdpSession(HostConfig& cfg, std::mutex& cfg_mtx, IScreenCapture* cap,
                       InputSink* sink, AudioSource audio)
    : cfg_(cfg), cap_(cap), input_sink_(sink), audio_(std::move(audio)), cfg_mtx_(cfg_mtx) {}
UdpSession::~UdpSession() { stop(); }

UdpSession::Status UdpSession::status() const {
    if (running_.load())
        return sending_video_.load() ? Status::Streaming : Status::Connecting;
    const auto reason = outcome_.load();
    if (reason != Status::Ready) return reason;
    if (const auto* capture = cap_; capture && !capture->is_alive())
        return capture->failed() ? Status::CaptureError : Status::CaptureStopped;
    return Status::Ready;
}

void UdpSession::fail(Status reason) {
    if (running_.load()) {
        auto expected = Status::Ready;
        outcome_.compare_exchange_strong(expected, reason);
        running_ = false;
    }
}

bool UdpSession::start(const IncomingStreamSession& req, uint16_t& out_bound_port) {
    std::lock_guard lock(lifecycle_);
    if (running_.load() || !req.authorize) return false;
    if (req.session_key.size() != 16 && req.session_key.size() != 32) return false;
    stop_locked();
    outcome_ = Status::Ready;
    sending_video_ = false;
    info_ = req;
    handshaken_ = authenticated_ = configured_ = false;
    recv_enc_seq_ = 0;
    last_verified_ms_ = now_ms();
    loss_pending_ = false;
    fec_enabled_ = false;
    burst_start_ = burst_count_ = repairs_ = control_retries_ = send_errors_ = 0;
    peer_ready_ = false;
    streaming_ = false;
    early_hid_list_.clear();
    net_test_started_ = false;
    ctrl_pkt_id_ = expected_ctrl_rx_id_ = 0;
    send_enc_seq_ = 0;
    ctrl_frag_buf_.clear();
    ctrl_frag_remain_ = 0;
    video_pkt_id_ = video_frame_id_ = 1;
    video_seq_ = 0;
    keyframe_req_.store(true);

    sock_ = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock_ < 0) { outcome_ = Status::SocketError; return false; }
    if (!selectable_socket(sock_)) { close_socket(sock_); sock_ = -1; outcome_ = Status::SocketError; return false; }
    int buf_sz = 2 * 1024 * 1024;
    setsockopt(sock_, SOL_SOCKET, SO_SNDBUF, &buf_sz, sizeof(buf_sz));
    setsockopt(sock_, SOL_SOCKET, SO_RCVBUF, &buf_sz, sizeof(buf_sz));

    uint16_t base;
    { std::lock_guard<std::mutex> lk(cfg_mtx_); base = cfg_.stream_port(); }
    bool bound = false;
    for (uint16_t off = 0; off < 10; ++off) {
        sockaddr_in ba{}; ba.sin_family = AF_INET; ba.sin_addr.s_addr = INADDR_ANY;
        ba.sin_port = htons(static_cast<uint16_t>(base + off));
        if (bind(sock_, reinterpret_cast<sockaddr*>(&ba), sizeof(ba)) == 0) {
            port_ = static_cast<uint16_t>(base + off);
            bound = true; break;
        }
    }
    if (!bound) { close_socket(sock_); sock_ = -1; outcome_ = Status::SocketError; return false; }
    out_bound_port = port_;
    awaiting_connect_ = true;
    running_.store(true);
    recv_thread_ = std::thread(&UdpSession::recv_loop, this);
    std::printf("[ASL/Session] Listening UDP %u for %s\n", port_, req.device_name.c_str());
    std::fflush(stdout);
    return true;
}

void UdpSession::stop() {
    std::lock_guard lock(lifecycle_);
    stop_locked();
}

void UdpSession::revoke(uint64_t id) {
    std::lock_guard lock(lifecycle_);
    if (info_.device_id == id) stop_locked();
}

bool UdpSession::cancel_pending(uint64_t id) {
    std::lock_guard lock(lifecycle_);
    // The first Connect and discovery cancellation race for the same grant.
    // Once Connect wins, only session traffic or a local revoke may stop it.
    if (!running_ || info_.device_id != id || !awaiting_connect_.exchange(false)) return false;
    stop_locked();
    return true;
}

void UdpSession::stop_locked() {
    awaiting_connect_ = false;
    running_.store(false);
    // Only the receive thread may create a media worker.
    if (recv_thread_.joinable()) recv_thread_.join();
    if (media_thread_.joinable()) media_thread_.join();
    if (audio_thread_.joinable()) audio_thread_.join();
    if (sock_ >= 0) {
        if (streaming_)
            std::printf("[ASL/Network] media retries=%zu control retries=%zu send errors=%zu\n",
                        repairs_, control_retries_, send_errors_);
        close_socket(sock_);
        sock_ = -1;
    }
    video_history_.clear();
    audio_history_.clear();
    reordered_.clear();
    pending_control_.clear();
    info_ = {};
}

bool UdpSession::send_raw(uint8_t type, uint8_t ch, int16_t frag, uint16_t pkt_id, const uint8_t* body, size_t len,
                          uint8_t retry, const sockaddr_in* probe) {
    std::lock_guard<std::mutex> lk(send_mtx_);
    if (sock_ < 0 || (!running_.load() && type != 9)) return false;
    if (probe ? (type != 0 || ch != 0) : !peer_ready_) return false;
    auto& pkt = datagram_;
    pkt.resize(13 + len + (has_crc_ ? 4 : 0));
    pkt[0] = (has_crc_ ? 0x80 : 0) | (type & 0x7F);
    pkt[1] = retry;
    pkt[2] = probe ? 0 : host_conn_id_;
    pkt[3] = probe ? 0 : client_conn_id_;
    pkt[4] = ch;
    put_u16(pkt.data() + 5, static_cast<uint16_t>(frag));
    put_u16(pkt.data() + 7, pkt_id);
    put_u32(pkt.data() + 9, stream_ts());
    if (body && len > 0) std::memcpy(pkt.data() + 13, body, len);
    if (has_crc_) {
        uint32_t crc = IHS_CRC32C(pkt.data(), 13 + len);
        put_u32(pkt.data() + 13 + len, crc);
    }
    const bool media = (type == 3 || type == 4 || type == 11 || type == 12) && !info_.network_test;
    if (media && !retry && type != 11 && type != 12) {
        auto& history = ch == 4 ? video_history_ : audio_history_;
        history.remember(now_ms(), pkt_id, type, frag, {body, len});
    }
    if (sendto(sock_, pkt.data(), pkt.size(), send_flags, reinterpret_cast<const sockaddr*>(probe ? probe : &peer_),
               sizeof(peer_)) < 0) {
        ++send_errors_;
        if (send_errors_ == 1 && !media)
            std::fprintf(stderr, "[ASL/Session] UDP %u send type=%u failed: %s\n", port_, type, std::strerror(errno));
        if (media && (errno == EAGAIN || errno == ENOBUFS)) loss_pending_ = true;
        return false;
    }
    return true;
}

void UdpSession::send_ack(uint8_t ch, uint16_t pkt_id, uint32_t orig_ts) {
    uint8_t ts[4]; put_u32(ts, orig_ts);
    send_raw(7 /*ACK*/, ch, 0, pkt_id, ts, 4);
}

static bool is_ctrl_encrypted(uint8_t t) {
    return t != k_EStreamControlClientHandshake && t != k_EStreamControlServerHandshake &&
           t != k_EStreamControlAuthenticationRequest && t != k_EStreamControlAuthenticationResponse;
}

void UdpSession::send_control(uint8_t msg_type, const uint8_t* pb, size_t len) {
    std::lock_guard lock(control_mtx_);
    std::vector<uint8_t> body;
    if (!is_ctrl_encrypted(msg_type)) {
        body.resize(1 + len);
        body[0] = msg_type;
        if (pb && len > 0) std::memcpy(body.data() + 1, pb, len);
    } else {
        uint64_t seq = send_enc_seq_++;
        std::vector<uint8_t> plain(8 + len);
        for (int i = 0; i < 8; ++i) plain[i] = static_cast<uint8_t>((seq >> (i * 8)) & 0xFF);
        if (pb && len > 0) std::memcpy(plain.data() + 8, pb, len);
        uint8_t iv[16]{};
        const mbedtls_md_info_t* md = mbedtls_md_info_from_type(MBEDTLS_MD_MD5);
        if (!md || mbedtls_md_hmac(md, info_.session_key.data(), info_.session_key.size(),
                                    plain.data(), plain.size(), iv) != 0) {
            fail(Status::ProtocolError);
            return;
        }
        size_t cap = plain.size() + 32;
        std::vector<uint8_t> cipher(cap);
        size_t clen = cap;
        if (IHS_CryptoSymmetricEncryptWithIV(plain.data(), plain.size(), iv, 16,
                info_.session_key.data(), info_.session_key.size(), false, cipher.data(), &clen) != 0) {
            fail(Status::ProtocolError);
            return;
        }
        body.resize(1 + 16 + clen);
        body[0] = msg_type;
        std::memcpy(body.data() + 1, iv, 16);
        std::memcpy(body.data() + 17, cipher.data(), clen);
    }
    // Retransmit the original encrypted payload, including its sequence number.
    if (pending_control_.size() >= 256) {
        fail(Status::TimedOut);
        return;
    }
    const auto id = ctrl_pkt_id_++;
    send_raw(5, 1, 0, id, body.data(), body.size());
    const auto now = now_ms();
    pending_control_[id] = PendingControl{std::move(body), now, now + 80};
}

void UdpSession::retry_control(std::span<const uint16_t> missing) {
    std::lock_guard lock(control_mtx_);
    const auto now = now_ms();
    for (auto& [id, msg] : pending_control_) {
        const bool fast = (msg.retries == 0 || now - msg.sent_ms >= 20) &&
                          std::find(missing.begin(), missing.end(), id) != missing.end();
        if (now < msg.next_ms && !fast) continue;
        if (msg.retries >= 5) {
            if (now >= msg.next_ms) {
                // Skipping a reliable sequence number stalls the receiver indefinitely.
                std::fprintf(stderr, "[ASL/Network] Control %u timed out\n", id);
                fail(Status::TimedOut);
                return;
            }
            continue;
        }
        send_raw(5, 1, 0, id, msg.wire.data(), msg.wire.size(), ++msg.retries);
        ++control_retries_;
        msg.sent_ms = now;
        msg.next_ms = now + std::min(640, 80 << msg.retries);
    }
}

void UdpSession::repair_media(uint8_t ch, uint16_t base, std::span<const uint8_t> feedback) {
    auto missing = missing_packets(base, feedback);
    if (missing.empty()) return;
    const auto now = now_ms();
    std::vector<MediaPacket> packets;
    {
        std::lock_guard lock(send_mtx_);
        auto& history = ch == 4 ? video_history_ : audio_history_;
        packets = history.repair(now, base, missing);
    }
    for (const auto& p : packets)
        send_raw(p.type, ch, p.fragment, p.id, p.body.data(), p.body.size(), p.retries);
    repairs_ += packets.size();
    // A single reordering event should not cut the encoder bitrate.
    if (now - burst_start_ >= 500) {
        burst_start_ = now;
        burst_count_ = 0;
    }
    burst_count_ += packets.size();
    if (burst_count_ >= 3) {
        loss_pending_ = true;
        burst_count_ = 0;
    }
}

void UdpSession::handle_control(const uint8_t* payload, size_t len) {
    if (len < 1) return;
    uint8_t mtype = payload[0];
    const uint8_t* pb = payload + 1;
    size_t pblen = len - 1;
    std::vector<uint8_t> dec_buf;
    if (is_ctrl_encrypted(mtype)) {
        if (!authenticated_ || !open_control(info_.session_key, recv_enc_seq_, {pb, pblen}, dec_buf)) {
            fail(Status::ProtocolError);
            return;
        }
        ++recv_enc_seq_;
        last_verified_ms_ = now_ms();
        pb = dec_buf.data() + 8;
        pblen = dec_buf.size() - 8;
    }

    if (mtype == k_EStreamControlClientHandshake && !handshaken_) {
        auto* hello = cclient_handshake_msg__unpack(nullptr, pblen, pb);
        if (!hello) return;
        cclient_handshake_msg__free_unpacked(hello, nullptr);
        handshaken_ = true;
        CServerHandshakeMsg hs = CSERVER_HANDSHAKE_MSG__INIT;
        CStreamingServerHandshakeInfo hi = CSTREAMING_SERVER_HANDSHAKE_INFO__INIT;
        hi.has_mtu = 1; hi.mtu = 1468;
        hs.info = &hi;
        auto b = pack_pb(reinterpret_cast<const ProtobufCMessage*>(&hs));
        send_control(k_EStreamControlServerHandshake, b.data(), b.size());
        std::printf("[ASL/Session] ServerHandshake sent\n");
    } else if (mtype == k_EStreamControlAuthenticationRequest && handshaken_ && !authenticated_) {
        auto* request = cauthentication_request_msg__unpack(nullptr, pblen, pb);
        authenticated_ = request && request->has_token &&
            valid_session_token(info_.session_key, {request->token.data, request->token.len}) &&
            info_.authorize();
        if (request) cauthentication_request_msg__free_unpacked(request, nullptr);
        CAuthenticationResponseMsg resp = CAUTHENTICATION_RESPONSE_MSG__INIT;
        resp.has_version = 1;
        resp.version = k_EStreamVersionCurrent;
        resp.has_result = 1;
        resp.result = authenticated_ ? CAUTHENTICATION_RESPONSE_MSG__AUTHENTICATION_RESULT__SUCCEEDED
                                     : CAUTHENTICATION_RESPONSE_MSG__AUTHENTICATION_RESULT__FAILED;
        auto b = pack_pb(reinterpret_cast<const ProtobufCMessage*>(&resp));
        send_control(k_EStreamControlAuthenticationResponse, b.data(), b.size());
        if (!authenticated_) { fail(Status::AuthError); return; }
        last_verified_ms_ = now_ms();
        std::printf("[ASL/Session] Authenticated client (net_test=%d)\n", info_.network_test ? 1 : 0);

        if (!info_.network_test) {
            {
                std::lock_guard lock(cfg_mtx_);
                video_settings_ = cfg_;
                microphone_sink_ = cfg_.microphone_sink;
                allow_hdr_ = cfg_.allow_hdr && cfg_.hdr_codec_enabled();
                input_revoked_ = !cfg_.allow_input;
                gamepad_revoked_ = !cfg_.allow_gamepad;
                info_.enable_input &= input_sink_ && cfg_.allow_input;
                info_.audio_channels = audio_ ? std::min(info_.audio_channels, cfg_.audio_channels) : 0;
            }
            if (video_settings_.prioritize_network_traffic) {
                int tos = 0x88; // DSCP AF41, ECN clear
                if (setsockopt(sock_, IPPROTO_IP, IP_TOS, &tos, sizeof(tos)) < 0)
                    std::perror("[ASL/Network] IP_TOS");
#ifdef SO_PRIORITY
                int priority = 5;
                if (setsockopt(sock_, SOL_SOCKET, SO_PRIORITY, &priority, sizeof(priority)) < 0)
                    std::perror("[ASL/Network] SO_PRIORITY");
#endif
            }
            offer_ = advertise_video(video_settings_, is_video_codec_available);
            if (offer_.empty()) {
                std::fprintf(stderr, "[ASL/Session] No enabled video encoder available\n");
                fail(!video_settings_.ffmpeg_enabled() && !video_settings_.pyrowave_enabled()
                         ? Status::CodecsDisabled : Status::EncoderError);
                return;
            }
            EStreamAudioCodec acodecs[] = {k_EStreamAudioCodecOpus, k_EStreamAudioCodecRaw};
            CNegotiationInitMsg init = CNEGOTIATION_INIT_MSG__INIT;
            PROTOBUF_C_SET_VALUE(init, reliable_data, false);
            init.supported_audio_codecs = acodecs; init.n_supported_audio_codecs = info_.audio_channels >= 6 ? 2 : info_.audio_channels ? 1 : 0;
            init.supported_video_codecs = offer_.data(); init.n_supported_video_codecs = offer_.size();
            PROTOBUF_C_SET_VALUE(init, supports_remote_hid, info_.enable_input && !gamepad_revoked_);
            PROTOBUF_C_SET_VALUE(init, supports_touch_input, info_.enable_input);
            auto nb = pack_pb(reinterpret_cast<const ProtobufCMessage*>(&init));
            send_control(k_EStreamControlNegotiationInit, nb.data(), nb.size());
        }
    } else if (mtype == k_EStreamControlNegotiationSetConfig && !info_.network_test && !configured_) {
        auto* msg = cnegotiation_set_config_msg__unpack(nullptr, pblen, pb);
        if (!msg) { fail(Status::ProtocolError); return; }
        auto candidates = negotiate_video(video_settings_, info_, offer_, *msg);
        if (auto* cc = msg->streaming_client_config; cc && cc->has_enable_input_streaming)
            info_.enable_input &= cc->enable_input_streaming;
        auto* client = msg->streaming_client_config;
        fec_enabled_ = client && client->has_enable_unreliable_fec && client->enable_unreliable_fec;
        audio_format_ = negotiate_audio(info_.audio_channels, *msg);
        info_.audio_channels = audio_format_.channels;
        auto* choice = msg->config;
        enable_hid_ = info_.enable_input && !gamepad_revoked_ && (!choice || !choice->has_enable_remote_hid || choice->enable_remote_hid);
        enable_touch_ = info_.enable_input && (!choice || !choice->has_enable_touch_input || choice->enable_touch_input);
        const auto* caps = msg->streaming_client_caps;
        const bool hdr_client = caps && caps->n_supported_colorspaces &&
            std::find(caps->supported_colorspaces, caps->supported_colorspaces + caps->n_supported_colorspaces,
                      k_EStreamColorspace_HDR10) != caps->supported_colorspaces + caps->n_supported_colorspaces;
        if (cap_) cap_->set_hdr_allowed(allow_hdr_);
        const bool hdr = allow_hdr_ && hdr_client && cap_ && cap_->hdr10();
        cnegotiation_set_config_msg__free_unpacked(msg, nullptr);
        if (hdr) {
            // Keep the client's order within the HDR and SDR fallback groups.
            std::vector<VideoProfile> hdr_candidates;
            for (auto p : candidates) {
                if (p.codec != CodecPref::HEVC && p.codec != CodecPref::AV1) continue;
                p.encoder.yuv444 = false;
                p.encoder.hdr10 = true;
                hdr_candidates.push_back(p);
            }
            candidates.insert(candidates.begin(), hdr_candidates.begin(), hdr_candidates.end());
        }
        // Opening the exact mode can fail even when the probe succeeded.
        for (const auto& p : candidates) {
            auto encoder = create_video_encoder(p.codec);
            if (!encoder->init(p.codec, p.width, p.height, p.fps, p.initial_kbps, p.quality,
                               video_settings_.latency, p.encoder)) continue;
            if (p.encoder.hdr10) std::printf("[ASL/Video] HDR10 (BT.2020/PQ)\n");
            prepared_ = std::move(encoder);
            profile_ = p;
            viewport_ = Viewport::fit(p.width, p.height, p.width, p.height);
            configured_ = true;
            CNegotiatedConfig rcfg = CNEGOTIATED_CONFIG__INIT;
            PROTOBUF_C_SET_VALUE(rcfg, reliable_data, false);
            PROTOBUF_C_SET_VALUE(rcfg, selected_audio_codec, audio_format_.codec);
            PROTOBUF_C_SET_VALUE(rcfg, selected_video_codec, p.wire_codec);
            PROTOBUF_C_SET_VALUE(rcfg, enable_remote_hid, enable_hid_);
            PROTOBUF_C_SET_VALUE(rcfg, enable_touch_input, enable_touch_);
            CNegotiationSetConfigMsg resp = CNEGOTIATION_SET_CONFIG_MSG__INIT;
            resp.config = &rcfg;
            auto rb = pack_pb(reinterpret_cast<const ProtobufCMessage*>(&resp));
            send_control(k_EStreamControlNegotiationSetConfig, rb.data(), rb.size());
            std::printf("[ASL/Session] Negotiated %dx%d@%d/%d codec=%d (%s) bitrate=%d kbps cap=%d kbps\n",
                        p.width, p.height, p.fps.num, p.fps.den, int(p.wire_codec), prepared_->encoder_name().c_str(),
                        p.initial_kbps, p.max_kbps);
            break;
        }
        if (!configured_) {
            std::fprintf(stderr, "[ASL/Session] %s\n", candidates.empty() ?
                         "No common video mode" : "Cannot open encoder for any common mode");
            fail(candidates.empty() ? Status::NoCommonCodec : Status::EncoderError);
        }
    } else if (mtype == k_EStreamControlNegotiationComplete && configured_ && !streaming_) {
        auto* complete = cnegotiation_complete_msg__unpack(nullptr, pblen, pb);
        if (!complete) return;
        cnegotiation_complete_msg__free_unpacked(complete, nullptr);
        streaming_ = true;
        std::printf("[ASL/Network] FEC=%d low latency=%d priority requested=%d\n",
                    fec_enabled_, video_settings_.low_latency_networking, video_settings_.prioritize_network_traffic);
        info_.enable_input &= !input_revoked_;
        enable_hid_ &= !gamepad_revoked_;
        if (info_.enable_input) {
            auto control = [this](uint8_t type, const ProtobufCMessage& msg) {
                auto body = pack_pb(&msg);
                send_control(type, body.data(), body.size());
            };
            input_ = std::make_unique<RemoteInput>(*input_sink_, [this](const auto& cmd){ send_hid(cmd); },
                                                   on_pad_, control, enable_hid_);
            input_->touch = enable_touch_;
        }
        std::printf("[ASL/Input] enabled=%d remote_hid=%d touch_input=%d early_list=%d\n",
                    info_.enable_input, enable_hid_, enable_touch_, !early_hid_list_.empty());
        if (input_ && enable_hid_ && !early_hid_list_.empty())
            input_->handle(k_EStreamControlRemoteHID, early_hid_list_, {}, 0, 0);
        early_hid_list_.clear();
        if (on_streaming_) on_streaming_(info_.enable_input);
        if (info_.audio_channels) audio_thread_ = std::thread(&UdpSession::audio_loop, this);
        media_thread_ = std::thread(&UdpSession::video_loop, this, std::move(prepared_), profile_);
    } else if (mtype == k_EStreamControlStartNetworkTest && info_.network_test && !net_test_started_) {
        net_test_started_ = true;
        media_thread_ = std::thread(&UdpSession::net_test_loop, this);
    } else if (mtype == k_EStreamControlQuitRequest) {
        std::printf("[ASL/Session] QuitRequest received\n");
        running_.store(false);
    } else if (streaming_ && mtype == k_EStreamControlStartMicrophoneData) {
        auto* format = cstart_audio_data_msg__unpack(nullptr, pblen, pb);
        if (format) {
            microphone_.start(microphone_sink_, *format);
            cstart_audio_data_msg__free_unpacked(format, nullptr);
        }
    } else if (streaming_ && mtype == k_EStreamControlStopMicrophoneData) {
        microphone_.stop();
    } else if (streaming_ && mtype == k_EStreamControlVideoOverflow) {
        if (auto* msg = cstream_video_overflow_msg__unpack(nullptr, pblen, pb)) {
            loss_pending_ = true;
            cstream_video_overflow_msg__free_unpacked(msg, nullptr);
        }
    } else if (!streaming_ && !info_.network_test && info_.enable_input && mtype == k_EStreamControlRemoteHID) {
        // Some clients enumerate controllers during negotiation. Only keep the
        // latest device list. Never replay input events from before streaming.
        if (RemoteInput::is_device_list({pb, pblen}))
            early_hid_list_.assign(pb, pb + pblen);
    } else if (streaming_ && input_ && !input_revoked_) {
        if (gamepad_revoked_) input_->disable_gamepad();
        input_->handle(mtype, {pb, pblen}, viewport_.load(), profile_.width, profile_.height);
    }
    std::fflush(stdout);
}

void UdpSession::send_hid(const CHIDMessageToRemote& cmd) {
    auto data = pack_pb(&cmd.base);
    CRemoteHIDMsg wrapper = CREMOTE_HIDMSG__INIT;
    wrapper.has_data = true;
    wrapper.data = {data.size(), data.data()};
    auto body = pack_pb(&wrapper.base);
    send_control(k_EStreamControlRemoteHID, body.data(), body.size());
}

void UdpSession::audio_loop() {
    const int channels = info_.audio_channels;
    const bool raw = audio_format_.codec == k_EStreamAudioCodecRaw;
    OpusStream encoder(raw ? 0 : channels);
    if (!raw && !encoder.ready()) {
        std::fprintf(stderr, "[ASL/Audio] Opus initialization failed\n");
        return;
    }
    uint16_t id = 1;
    bool started = false;
    auto submit = [&](AudioPacket packet) {
        if (!running_) return;
        if (!started) {
            CStartAudioDataMsg msg = CSTART_AUDIO_DATA_MSG__INIT;
            msg.channel = 3;
            PROTOBUF_C_SET_VALUE(msg, codec, audio_format_.codec);
            PROTOBUF_C_SET_VALUE(msg, frequency, sample_rate);
            PROTOBUF_C_SET_VALUE(msg, channels, channels);
            std::vector<uint8_t> codec_data;
            if (raw) {
                CAudioFormat format = CAUDIO_FORMAT__INIT;
                format.format = k_EAudioFormat16BitLittleEndian;
                PROTOBUF_C_SET_VALUE(format, frequency, sample_rate);
                PROTOBUF_C_SET_VALUE(format, channels, channels);
                codec_data = pack_pb(&format.base);
                msg.has_codec_data = true;
                msg.codec_data = {codec_data.size(), codec_data.data()};
            }
            auto body = pack_pb(&msg.base);
            send_control(k_EStreamControlStartAudioData, body.data(), body.size());
            started = true;
            std::printf("[ASL/Audio] %s 48000 Hz, %d channel(s)\n", raw ? "PCM" : "Opus", channels);
        }
        std::array<uint8_t, 13 + 1275> frame{};
        frame[0] = k_EStreamDataPacket;
        put_u16(frame.data() + 1, id);
        put_u32(frame.data() + 3, stream_ts());
        std::copy(packet.begin(), packet.end(), frame.begin() + 13);
        send_raw(3, 3, 0, id++, frame.data(), 13 + packet.size());
    };
    // 60 samples per channel at 48 kHz keeps uncompressed 7.1 below the MTU.
    std::array<uint8_t, 60 * 8 * sizeof(int16_t)> pcm{};
    size_t used = 0;
    audio_(channels, running_, [&](Samples samples) {
        if (!raw) {
            encoder.push(samples, submit);
            return;
        }
        const size_t block = 60 * channels * sizeof(int16_t);
        for (int16_t sample : samples) {
            if (!running_) break;
            put_u16(pcm.data() + used, static_cast<uint16_t>(sample));
            used += sizeof(int16_t);
            if (used == block) {
                submit({pcm.data(), used});
                used = 0;
            }
        }
    });
    if (running_) {
        if (started) send_control(k_EStreamControlStopAudioData, nullptr, 0);
        std::fprintf(stderr, "[ASL/Audio] Desktop monitor unavailable. Continuing video only. Check PulseAudio or PipeWire-Pulse.\n");
    }
}

bool UdpSession::send_video_frame(const uint8_t* annexb, size_t len, bool keyframe) {
    uint32_t ts = stream_ts();
    auto& frame = video_frame_;
    frame.resize(20 + len);
    frame[0] = k_EStreamDataPacket;
    const auto frame_id = video_frame_id_++;
    put_u16(frame.data() + 1, frame_id);
    put_u32(frame.data() + 3, ts);
    put_u16(frame.data() + 7, 0);
    put_u32(frame.data() + 9, 0);
    put_u16(frame.data() + 13, video_seq_++);
    frame[15] = 0x08 /*FrameFinish*/ | (keyframe ? 0x10 /*KeyFrame*/ : 0x00);
    put_u16(frame.data() + 16, 0);
    put_u16(frame.data() + 18, 0);
    std::memcpy(frame.data() + 20, annexb, len);

    constexpr size_t kChunk = 1350;
    const bool fec = fec_enabled_ && fec_group_.encode(frame);
    const size_t count = fec ? fec_group_.count() : (frame.size() + kChunk - 1) / kChunk;
    // Spread large frames in small bursts on an absolute schedule. Never hold
    // the send lock while sleeping or accumulate debt after a late wakeup.
    const auto start = std::chrono::steady_clock::now();
    const int frame_us = int(1000000LL * profile_.fps.den / profile_.fps.num);
    const int budget = video_settings_.low_latency_networking ?
                       std::min(1000, frame_us / 8) : std::min(4000, frame_us / 4);
    bool frame_sent = true;
    for (size_t i = 0; i < count && running_.load(); ++i) {
        if (i && i % 8 == 0)
            std::this_thread::sleep_until(start + std::chrono::microseconds(budget * i / count));
        if (fec) {
            auto shard = fec_group_.packet(i);
            if (!send_raw(11, 4, i, frame_id, shard.data(), shard.size())) frame_sent = false;
        } else {
            size_t off = i * kChunk;
            int16_t fragment = static_cast<int16_t>(i == 0 ? count - 1 : i - 1);
            if (!send_raw(i == 0 ? 3 : 4, 4, fragment, video_pkt_id_++, frame.data() + off,
                          std::min(kChunk, frame.size() - off))) frame_sent = false;
        }
    }
    return frame_sent && running_.load();
}

bool UdpSession::send_pyrowave_frame(const EncodedPacket& ep) {
    if (ep.annexb.empty() || ep.packets.empty())
        return false;
    const uint32_t ts = stream_ts();
    const uint16_t frame_id = video_frame_id_++;

    auto write_varint = [](std::vector<uint8_t>& out, uint32_t v) {
        while (v >= 0x80) {
            out.push_back(uint8_t((v & 0x7F) | 0x80));
            v >>= 7;
        }
        out.push_back(uint8_t(v));
    };

    // Steam CVideoFrameHeader on ch=4 type=12: uint16_t pb_len + protobuf
    // (3=codec, 5=yuv420, 6=yuv444, 7=colorspace BT709_Full, 11=width, 12=height, 13=cursor_captured).
    const uint8_t is_444 = profile_.encoder.yuv444 ? 1 : 0;
    std::vector<uint8_t> pb{0x18, 0x09, 0x28, static_cast<uint8_t>(1 - is_444), 0x30, is_444, 0x38, 0x04, 0x58};
    write_varint(pb, static_cast<uint32_t>(profile_.width));
    pb.push_back(0x60);
    write_varint(pb, static_cast<uint32_t>(profile_.height));
    pb.push_back(0x68);
    pb.push_back(0x00);

    std::vector<uint8_t> header(2 + pb.size());
    put_u16(header.data(), static_cast<uint16_t>(pb.size()));
    std::memcpy(header.data() + 2, pb.data(), pb.size());

    // Critical chunk0 (flags 0x02 -> 0x00 -> 0x04) must stay within Steam's 64-packet
    // limit (and >= 2 packets so b2=0 has flags=0x02, matching Steam's wire layout).
    // Remaining PyroWave packets are sent as standalone 0x06 packets.
    constexpr size_t kChunk = 1420;
    constexpr size_t kMaxChunk0Packets = 48;
    constexpr size_t kMaxChunk0Bytes = kMaxChunk0Packets * kChunk;

    auto& chunk0 = video_frame_;
    chunk0.assign(header.begin(), header.end());
    const size_t desired_crit = std::clamp<size_t>(ep.critical_packets, 1, ep.packets.size());
    size_t split = 0;
    while (split < desired_crit) {
        const auto [off, plen] = ep.packets[split];
        if (off + plen > ep.annexb.size())
            break;
        if (split > 0 && chunk0.size() + plen > kMaxChunk0Bytes)
            break;
        chunk0.insert(chunk0.end(), ep.annexb.data() + off, ep.annexb.data() + off + plen);
        ++split;
    }

    size_t c0_count = (chunk0.size() + kChunk - 1) / kChunk;
    // Ensure chunk0 has at least 2 packets so the first packet always carries flags=0x02.
    size_t c0_first_len = kChunk;
    if (c0_count == 1 && chunk0.size() > header.size() + 8) {
        c0_count = 2;
        c0_first_len = header.size() + 8;
    }
    const size_t tail_count = std::min<size_t>(ep.packets.size() - split, 254 - std::min<size_t>(c0_count, 254));
    const size_t total_count = c0_count + tail_count;

    const auto start = std::chrono::steady_clock::now();
    const int frame_us = int(1000000LL * profile_.fps.den / profile_.fps.num);
    const int budget = video_settings_.low_latency_networking ?
                       std::min(4000, frame_us / 3) : std::min(8000, frame_us / 2);

    std::vector<uint8_t> pkt(19 + kChunk);
    pkt[0] = k_EStreamDataPacket;
    put_u16(pkt.data() + 1, frame_id);
    put_u32(pkt.data() + 3, ts);
    std::fill(pkt.begin() + 7, pkt.begin() + 13, 0);

    bool frame_sent = true;
    size_t sent_idx = 0;
    size_t c0_off = 0;
    for (size_t i = 0; i < c0_count && running_.load(); ++i) {
        if (sent_idx && sent_idx % 8 == 0)
            std::this_thread::sleep_until(start + std::chrono::microseconds(budget * sent_idx / total_count));
        const size_t max_len = (i == 0) ? c0_first_len : kChunk;
        const size_t chunk_len = std::min(max_len, chunk0.size() - c0_off);
        pkt[13] = static_cast<uint8_t>((i == 0 ? 0x02 : 0) | (i + 1 == c0_count ? 0x04 : 0));
        pkt[14] = static_cast<uint8_t>(i);
        pkt[15] = static_cast<uint8_t>(sent_idx);
        pkt[16] = 0;
        put_u16(pkt.data() + 17, static_cast<uint16_t>(chunk_len));
        std::memcpy(pkt.data() + 19, chunk0.data() + c0_off, chunk_len);
        c0_off += chunk_len;
        if (!send_raw(12, 4, 0, 0, pkt.data(), 19 + chunk_len))
            frame_sent = false;
        ++sent_idx;
    }

    for (size_t j = 0; j < tail_count && running_.load(); ++j) {
        if (sent_idx && sent_idx % 8 == 0)
            std::this_thread::sleep_until(start + std::chrono::microseconds(budget * sent_idx / total_count));
        const auto [off, plen] = ep.packets[split + j];
        if (off + plen > ep.annexb.size() || plen > kChunk)
            continue;
        pkt[13] = 0x06;
        pkt[14] = 0;
        pkt[15] = static_cast<uint8_t>(sent_idx);
        pkt[16] = 0;
        put_u16(pkt.data() + 17, static_cast<uint16_t>(plen));
        std::memcpy(pkt.data() + 19, ep.annexb.data() + off, plen);
        if (!send_raw(12, 4, 0, 0, pkt.data(), 19 + plen))
            frame_sent = false;
        ++sent_idx;
    }

    // End-of-frame marker (flags=0x10, size=0), sent twice like upstream Steam.
    pkt[13] = 0x10;
    pkt[14] = 0;
    pkt[15] = static_cast<uint8_t>(sent_idx);
    pkt[16] = 0;
    put_u16(pkt.data() + 17, 0);
    for (int r = 0; r < 2 && running_.load(); ++r) {
        if (!send_raw(12, 4, 0, 0, pkt.data(), 19))
            frame_sent = false;
    }
    return frame_sent && running_.load();
}

void UdpSession::send_bitrate(int kbps) {
    CSetTargetBitrateMsg msg = CSET_TARGET_BITRATE_MSG__INIT;
    msg.bitrate = kbps * 1000; // Video callbacks expect bps. Network tests use kbps.
    auto body = pack_pb(&msg.base);
    send_control(k_EStreamControlSetTargetBitrate, body.data(), body.size());
}

void UdpSession::video_loop(std::unique_ptr<IVideoEncoder> encoder, VideoProfile p) {
    auto& enc = *encoder;
    BitrateController bitrate(p, now_ms());
    const auto tick = std::chrono::nanoseconds(1000000000LL * p.fps.den / p.fps.num);
    const int ceil_fps = int((int64_t(p.fps.num) + p.fps.den - 1) / p.fps.den);
    // Объявляем размер, заголовок, видеоканал и имя энкодера клиенту
    CSetCaptureSizeMsg csz = CSET_CAPTURE_SIZE_MSG__INIT;
    PROTOBUF_C_SET_VALUE(csz, width, p.width); PROTOBUF_C_SET_VALUE(csz, height, p.height);
    auto b_csz = pack_pb(reinterpret_cast<const ProtobufCMessage*>(&csz));
    send_control(k_EStreamControlSetCaptureSize, b_csz.data(), b_csz.size());

    CSetTitleMsg ttl = CSET_TITLE_MSG__INIT;
    char tstr[] = "AnySteamLink"; ttl.text = tstr;
    auto b_ttl = pack_pb(reinterpret_cast<const ProtobufCMessage*>(&ttl));
    send_control(k_EStreamControlSetTitle, b_ttl.data(), b_ttl.size());

    CSetTargetFramerateMsg rate = CSET_TARGET_FRAMERATE_MSG__INIT;
    rate.framerate = ceil_fps;
    PROTOBUF_C_SET_VALUE(rate, framerate_numerator, p.fps.num);
    PROTOBUF_C_SET_VALUE(rate, framerate_denominator, p.fps.den);
    auto frame_rate = pack_pb(&rate.base);
    send_control(k_EStreamControlSetTargetFramerate, frame_rate.data(), frame_rate.size());
    send_bitrate(p.initial_kbps);

    CStartVideoDataMsg sv = CSTART_VIDEO_DATA_MSG__INIT;
    sv.channel = 4;
    PROTOBUF_C_SET_VALUE(sv, codec, p.wire_codec);
    PROTOBUF_C_SET_VALUE(sv, width, p.width);
    PROTOBUF_C_SET_VALUE(sv, height, p.height);
    auto b_sv = pack_pb(reinterpret_cast<const ProtobufCMessage*>(&sv));
    // Newer CStartVideoDataMsg fields not in legacy remoteplay.pb-c.h:
    //   field 6: colorspace (k_EStreamColorspace_BT601 = 1, k_EStreamColorspace_BT709_Full = 4)
    //   field 7: video_frame_headers = true (required for type=12 CVideoFrameHeader parsing!)
    b_sv.push_back(0x30);
    b_sv.push_back(p.encoder.hdr10 ? k_EStreamColorspace_HDR10 : p.codec == CodecPref::Pyrowave ? 0x04 : 0x01);
    if (p.codec == CodecPref::Pyrowave) {
        b_sv.push_back(0x38);
        b_sv.push_back(0x01);
    }
    send_control(k_EStreamControlStartVideoData, b_sv.data(), b_sv.size());

    CVideoEncoderInfoMsg ei = CVIDEO_ENCODER_INFO_MSG__INIT;
    std::string einfo = "AnySteamLink " + enc.encoder_name();
    ei.info = einfo.data();
    auto b_ei = pack_pb(reinterpret_cast<const ProtobufCMessage*>(&ei));
    send_control(k_EStreamControlVideoEncoderInfo, b_ei.data(), b_ei.size());

    const bool show_ov = video_settings_.show_overlay;
    auto* capture = cap_;
    if (capture && !capture->is_alive()) {
        if (!capture->init(p.width, p.height, ceil_fps)) {
            fail(capture->failed() ? Status::CaptureError : Status::CaptureStopped);
            return;
        }
    }

    CapturedFrame cf; cf.width = p.width; cf.height = p.height;
    cf.rgba.resize(static_cast<size_t>(p.width) * static_cast<size_t>(p.height) * 4u, 24);
    EncodedPacket ep;
    auto next_tick = std::chrono::steady_clock::now();

    uint64_t next_keyframe_request = 0, retry_bitrate = 0;
    int applied = p.initial_kbps;
    uint64_t last_encoded = now_ms(), last_sent = last_encoded;
    while (running_.load()) {
        uint64_t tnow = now_ms();
        if (tnow >= next_keyframe_request && keyframe_req_.exchange(false)) {
            enc.request_keyframe();
            next_keyframe_request = tnow + 100;
        }
        const int target = bitrate.update(tnow, loss_pending_.exchange(false));
        if (target != applied && tnow >= retry_bitrate) {
            if (enc.set_bitrate(target)) {
                std::printf("[ASL/Network] Target %d -> %d kbps\n", applied, target);
                applied = target;
                send_bitrate(applied);
            } else {
                std::fprintf(stderr, "[ASL/Network] Cannot change bitrate, keeping %d kbps\n", applied);
                retry_bitrate = tnow + 1000;
            }
        }
        if (capture && !capture->is_alive()) {
            std::printf("[ASL/Session] Capture stopped by user in tray, disconnecting client\n");
            std::fflush(stdout);
            fail(capture->failed() ? Status::CaptureError : Status::CaptureStopped);
            break;
        }
        if (!cap_ || !cap_->grab(cf)) {
            if (p.encoder.hdr10) {
                if (tnow - last_encoded >= 5000) {
                    fail(Status::CaptureError);
                    break;
                }
                next_tick = std::chrono::steady_clock::now() + tick;
                std::this_thread::sleep_until(next_tick);
                continue;
            }
            cf.format = CaptureFormat::Rgba8;
            // Видимая синяя заливка ожидания, если кадр ещё не готов
            cf.width = p.width; cf.height = p.height;
            cf.rgba.resize(static_cast<size_t>(p.width) * p.height * 4u);
            for (size_t i = 0; i < cf.rgba.size(); i += 4) { cf.rgba[i]=22; cf.rgba[i+1]=52; cf.rgba[i+2]=112; cf.rgba[i+3]=255; }
        }
        if (!p.encoder.hdr10) tone_map_to_sdr(cf);
        if (show_ov && !p.encoder.hdr10 && cf.width > 120 && cf.height > 40) {
            // Компактный индикатор активности/битрейта (управляется только настройкой на ПК)
            int bar_w = std::clamp((applied * 100) / p.max_kbps, 10, 100);
            for (int y = 12; y < 24; ++y) {
                uint8_t* row = cf.rgba.data() + static_cast<size_t>(y) * cf.width * 4u;
                for (int x = 12; x < 12 + bar_w; ++x) {
                    row[x * 4 + 0] = 86; row[x * 4 + 1] = 228; row[x * 4 + 2] = 138; row[x * 4 + 3] = 255;
                }
            }
        }
        cf.pts_us = tnow * 1000ULL;
        if (enc.encode(cf, ep) && !ep.annexb.empty()) {
            viewport_ = ep.viewport;
            last_encoded = tnow;
            const bool sent = (p.codec == CodecPref::Pyrowave)
                                  ? send_pyrowave_frame(ep)
                                  : send_video_frame(ep.annexb.data(), ep.annexb.size(), ep.is_keyframe);
            if (sent) {
                last_sent = tnow;
                sending_video_ = true;
            }
        }
        constexpr uint64_t video_timeout_ms = 5000;
        if (tnow - last_encoded >= video_timeout_ms) {
            fail(Status::EncoderError);
            break;
        }
        if (tnow - last_sent >= video_timeout_ms) {
            fail(Status::SocketError);
            break;
        }
        next_tick = std::max(next_tick + tick, std::chrono::steady_clock::now());
        std::this_thread::sleep_until(next_tick);
    }
    enc.shutdown();
}

void UdpSession::net_test_loop() {
    uint8_t payload[1400]{};
    uint16_t pid = 1;
    int kbps = 5000;
    for (int sec = 0; sec < 15 && running_.load(); ++sec) {
        kbps = std::min(50000, 5000 + sec * 4000);
        CSetTargetBitrateMsg bm = CSET_TARGET_BITRATE_MSG__INIT;
        bm.bitrate = kbps;
        auto b = pack_pb(reinterpret_cast<const ProtobufCMessage*>(&bm));
        send_control(k_EStreamControlSetTargetBitrate, b.data(), b.size());
        int pkts_per_sec = std::max(10, (kbps * 1000) / (8 * 1400));
        auto step = std::chrono::microseconds(1000000 / pkts_per_sec);
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < pkts_per_sec && running_.load(); ++i) {
            send_raw(3, 3, 0, pid++, payload, sizeof(payload));
            t0 += step;
            std::this_thread::sleep_until(t0);
        }
    }
}

void UdpSession::receive_control(uint8_t type, int16_t frag, std::span<const uint8_t> body) {
    if ((type == 5 && (frag < 0 || frag > 64 || ctrl_frag_remain_)) ||
        (type == 6 && (ctrl_frag_remain_ <= 0 || ctrl_frag_buf_.size() + body.size() > 65536))) {
        fail(Status::ProtocolError);
        return;
    }
    if (type == 5 && !frag) {
        handle_control(body.data(), body.size());
    } else if (type == 5) {
        ctrl_frag_buf_.assign(body.begin(), body.end());
        ctrl_frag_remain_ = frag;
    } else {
        ctrl_frag_buf_.insert(ctrl_frag_buf_.end(), body.begin(), body.end());
        if (--ctrl_frag_remain_ == 0) {
            handle_control(ctrl_frag_buf_.data(), ctrl_frag_buf_.size());
            ctrl_frag_buf_.clear();
        }
    }
}

void UdpSession::recv_loop() {
    uint8_t buf[4096];
    unsigned received = 0, bad_crc = 0, short_packets = 0, pings = 0, burst = 0, connects = 0;
    auto window = now_ms();
    while (running_.load()) {
        if (now_ms() - last_verified_ms_ > (authenticated_ ? 30000u : 10000u)) {
            const char* stage = !peer_ready_ ? "Connect" : !handshaken_ ? "ClientHandshake" :
                                !authenticated_ ? "Authentication" : "session traffic";
            std::printf("[ASL/Session] UDP %u timeout waiting for %s "
                        "(received=%u connects=%u pings=%u bad_crc=%u short=%u)\n",
                        port_, stage, received, connects, pings, bad_crc, short_packets);
            std::fflush(stdout);
            fail(Status::TimedOut);
            break;
        }
        if (input_revoked_) input_.reset();
        if (input_) {
            if (gamepad_revoked_) input_->disable_gamepad();
            input_->poll_feedback();
        }
        retry_control();
        fd_set rfds; FD_ZERO(&rfds); FD_SET(sock_, &rfds);
        timeval tv{0, 20000};
        if (select(sock_ + 1, &rfds, nullptr, nullptr, &tv) <= 0) continue;
        sockaddr_in from{}; socklen_t flen = sizeof(from);
        ssize_t n = recvfrom(sock_, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &flen);
        if (!running_.load() || n < 0 || from.sin_addr.s_addr != info_.client_addr.sin_addr.s_addr) continue;
        ++received;
        if (n < 13) { ++short_packets; continue; }
        bool crc = (buf[0] & 0x80) != 0;
        uint8_t type = buf[0] & 0x7F;
        uint8_t src_id = buf[2], ch = buf[4];
        uint16_t pkt_id = get_u16(buf + 7);
        uint32_t ts = get_u32(buf + 9);
        size_t blen = static_cast<size_t>(n) - 13;
        const bool valid_crc = !crc || (blen >= 4 && IHS_CRC32C(buf, n - 4) == get_u32(buf + n - 4));
        if (!peer_ready_ && received <= 4) {
            std::printf("[ASL/Session] Before Connect: src_port=%u bytes=%zd type=%u ch=%u crc=%s\n",
                        ntohs(from.sin_port), n, type, ch, !crc ? "none" : valid_crc ? "ok" : "invalid");
            std::fflush(stdout);
        }
        if (!valid_crc) { ++bad_crc; continue; }
        if (crc) blen -= 4;
        const uint8_t* body = buf + 13;
        if (type == 0 /*Unconnected*/) {
            if (ch != 0) continue;
            const auto now = now_ms();
            if (now - window >= 1000) { window = now; burst = 0; }
            if (burst >= 32) continue;
            const auto reply = ping_response(body, blen);
            if (reply.empty()) continue;
            ++burst;
            ++pings;
            // Never bind the peer, refresh its timeout or authorize input here.
            send_raw(0, 0, 0, 0, reply.data(), reply.size(), 0, &from);
            continue;
        }

        if (peer_ready_ && (from.sin_port != peer_.sin_port || src_id != client_conn_id_)) continue;
        if (type == 1 /*Connect*/) {
            if (ch != 0 || handshaken_) continue;
            if (!peer_ready_ && !awaiting_connect_.exchange(false)) continue;
            peer_ = from; peer_ready_ = true; client_conn_id_ = src_id; has_crc_ = true;
            // Steam Link requires exactly 17 bytes before the CRC. Echo this
            // Connect's four timestamp bytes, including on every retransmit.
            send_raw(2 /*ConnectACK*/, 0, 0, 0, buf + 9, 4);
            if (++connects <= 2) {
                std::printf("[ASL/Session] ConnectACK %s (clientConnId=%u, timestamp echoed)\n",
                            connects == 1 ? "sent" : "repeated", client_conn_id_);
                std::fflush(stdout);
            }
        } else if (!peer_ready_ || buf[3] != host_conn_id_ || !crc) {
            continue;
        } else if (type == 7 && ch == 1) {
            std::lock_guard lock(control_mtx_);
            if (pending_control_.contains(pkt_id)) {
                // Cumulative ACK, including across the 16-bit packet id wrap.
                std::erase_if(pending_control_, [pkt_id](const auto& entry) {
                    return static_cast<uint16_t>(pkt_id - entry.first) < 0x8000;
                });
            }
        } else if (type == 8 && ch == 1) {
            retry_control(missing_packets(pkt_id, {body, blen}));
        } else if (type == 5 /*Reliable*/ || type == 6 /*ReliableFrag*/) {
            int16_t frag = static_cast<int16_t>(get_u16(buf + 5));
            const auto delta = static_cast<int16_t>(pkt_id - expected_ctrl_rx_id_);
            if (ch == 1 && delta > 64) continue;
            send_ack(ch, pkt_id, ts);
            if (authenticated_ && ch == 2 && type == 5 && blen > 1 && body[0] == k_EStreamStatsLogMessage) {
                if (auto* log_msg = clog_msg__unpack(nullptr, blen - 1, body + 1)) {
                    if (log_msg->message && log_msg->message[0] != '\0') {
                        std::string line(log_msg->message);
                        while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
                            line.pop_back();
                        for (char& c : line)
                            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
                        if (!line.empty()) {
                            std::printf("[ASL/Client] %s\n", line.c_str());
                            std::fflush(stdout);
                        }
                    }
                    clog_msg__free_unpacked(log_msg, nullptr);
                }
            }
            if (ch != 1 || delta < 0) continue;
            if (delta > 0) {
                reordered_.try_emplace(pkt_id, QueuedControl{type, frag, {body, body + blen}});
                continue;
            }
            ++expected_ctrl_rx_id_;
            receive_control(type, frag, {body, blen});
            while (running_) {
                auto next = reordered_.extract(expected_ctrl_rx_id_);
                if (next.empty()) break;
                ++expected_ctrl_rx_id_;
                const auto& item = next.mapped();
                receive_control(item.type, item.fragment, item.body);
            }
        } else if (streaming_ && type == 3 /*Unreliable*/ && ch == 4 && blen >= 1 && body[0] == k_EStreamDataLost) {
            keyframe_req_.store(true);
            loss_pending_ = true;
        } else if (streaming_ && type == 3 && get_u16(buf + 5) == 0) {
            microphone_.receive(ch, {body, blen});
        } else if (streaming_ && type == 10 /*UnreliableNack*/ && (ch == 3 || ch == 4)) {
            repair_media(ch, pkt_id, {body, blen});
        } else if (type == 9 /*Disconnect*/) {
            std::printf("[ASL/Session] Client disconnected\n"); std::fflush(stdout);
            running_.store(false);
            break;
        }
    }
    if (peer_ready_) send_raw(9, 0, 0, 0, nullptr, 0);
    prepared_.reset();
    input_.reset();
    microphone_.stop();
    if (on_disc_) on_disc_();
}
} // namespace asl
