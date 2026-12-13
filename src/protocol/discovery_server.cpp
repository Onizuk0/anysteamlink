#include "audio/audio.hpp"
#include "protocol/discovery_server.hpp"
#include "protocol/auth.hpp"
#include "protocol/discovery_process.hpp"
#include <algorithm>

#ifndef _WIN32
#include "protocol/lan_discovery.hpp"
#endif
#include "protocol/search_probe.hpp"
#include <cerrno>
#include <ctime>
#ifndef _WIN32
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#include <iphlpapi.h>
#endif
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>
#include <utility>

extern "C" {
#include "protobuf/discovery.pb-c.h"
#include "crypto.h"
#include "endianness.h"
}

namespace asl {
namespace {
constexpr uint8_t kMagic[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0x21, 0x4C, 0x5F, 0xA0};

void write_u32le(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(v & 0xFF); out.push_back((v >> 8) & 0xFF);
    out.push_back((v >> 16) & 0xFF); out.push_back((v >> 24) & 0xFF);
}
uint32_t read_u32le(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
bool same_endpoint(const sockaddr_in& a, const sockaddr_in& b) {
    return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
} // namespace

DiscoveryServer::DiscoveryServer(HostConfig& cfg, std::mutex& cfg_mtx, std::string cfg_path)
    : cfg_(cfg), cfg_mtx_(cfg_mtx), cfg_path_(std::move(cfg_path)) {}

DiscoveryServer::~DiscoveryServer() { stop(); }

bool DiscoveryServer::start(int search_pipe) {
    stop();
    {
        std::lock_guard lock(cfg_mtx_);
        bound_port_ = cfg_.discovery_port;
    }
    if (search_pipe >= FD_SETSIZE || (search_pipe >= 0 && bound_port_ == steam_port))
        return false;
    sock_ = socket(AF_INET, datagram_flags, 0);
    if (sock_ < 0) return false;
    if (!selectable_socket(sock_)) { close_socket(sock_); sock_ = -1; return false; }
    int one = 1;
    // Never share or steal Steam's unicast traffic. Only --standalone uses 27036.
    setsockopt(sock_, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(bound_port_);
    if (bind(sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close_socket(sock_);
        sock_ = -1;
        return false;
    }
    searches_ = replies_ = 0;
    search_log_ = {};
    search_mode_ = bound_port_ == steam_port ? SearchMode::Standalone : SearchMode::Checking;
    running_.store(true);
    worker_ = std::thread(&DiscoveryServer::worker_loop, this, search_pipe);
    return true;
}

void DiscoveryServer::stop() {
    running_.store(false);
    if (worker_.joinable()) worker_.join();
    {
        std::lock_guard lock(helper_mtx_);
        requested_helper_.reset();
        requested_pipe_ = -1;
    }
    if (sock_ >= 0) { close_socket(sock_); sock_ = -1; }
    last_grant_.reset();
    proof_.reset();
    std::lock_guard lk(pin_mtx_);
    pending_pin_.reset();
    candidate_.reset();
}

bool DiscoveryServer::enable_steam_search(std::unique_ptr<DiscoveryProcess> receiver, int search_pipe) {
    std::lock_guard lock(helper_mtx_);
    if (!running_ || search_mode_ == SearchMode::Standalone || search_pipe < 0 || search_pipe >= FD_SETSIZE)
        return false;
    if (requested_helper_ || standard_search() || search_mode_ == SearchMode::Waiting) return true;
    requested_helper_ = std::move(receiver);
    requested_pipe_ = search_pipe;
    return true;
}

bool DiscoveryServer::steam_search_starting() const {
    std::lock_guard lock(helper_mtx_);
    return requested_helper_ || search_mode_ == SearchMode::Waiting;
}

std::optional<PendingPinRequest> DiscoveryServer::pending_pin() const {
    std::lock_guard<std::mutex> lk(pin_mtx_);
    if (pending_pin_ && pending_pin_->expires > Clock::now()) return pending_pin_;
    return std::nullopt;
}

bool DiscoveryServer::send_packet(const sockaddr_in& to, int msg_type, const uint8_t* body, size_t body_len) {
    if (sock_ < 0) return false;
    CMsgRemoteClientBroadcastHeader hdr = CMSG_REMOTE_CLIENT_BROADCAST_HEADER__INIT;
    {
        std::lock_guard<std::mutex> lk(cfg_mtx_);
        hdr.has_client_id = 1; hdr.client_id = cfg_.host_client_id;
    }
    hdr.has_msg_type = 1; hdr.msg_type = static_cast<ERemoteClientBroadcastMsg>(msg_type);
    hdr.has_instance_id = 1; hdr.instance_id = 1;

    size_t hlen = cmsg_remote_client_broadcast_header__get_packed_size(&hdr);
    std::vector<uint8_t> pkt;
    pkt.reserve(8 + 4 + hlen + 4 + body_len);
    pkt.insert(pkt.end(), kMagic, kMagic + 8);
    write_u32le(pkt, static_cast<uint32_t>(hlen));
    size_t off = pkt.size(); pkt.resize(off + hlen);
    cmsg_remote_client_broadcast_header__pack(&hdr, pkt.data() + off);
    write_u32le(pkt, static_cast<uint32_t>(body_len));
    if (body && body_len > 0) pkt.insert(pkt.end(), body, body + body_len);
    const auto n = sendto(sock_, pkt.data(), pkt.size(), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
    if (n < 0) std::perror("[ASL/Discovery] sendto");
    return n == static_cast<ssize_t>(pkt.size());
}

bool DiscoveryServer::send_status(const sockaddr_in& to) {
    CMsgRemoteClientBroadcastStatus st = CMSG_REMOTE_CLIENT_BROADCAST_STATUS__INIT;
    CMsgRemoteClientBroadcastStatus__User usr = CMSG_REMOTE_CLIENT_BROADCAST_STATUS__USER__INIT;
    CMsgRemoteClientBroadcastStatus__User* users[1] = {&usr};
    std::string hname;
    {
        std::lock_guard<std::mutex> lk(cfg_mtx_);
        hname = cfg_.host_name;
        usr.has_steamid = 1; usr.steamid = cfg_.host_steam_id;

        st.has_connect_port = 1; st.connect_port = bound_port_;
    }
    st.has_version = 1; st.version = 8;
    st.has_min_version = 1; st.min_version = 6;
    st.hostname = hname.data();
    st.has_enabled_services = 1;
    st.enabled_services = k_ERemoteClientServiceRemoteControl | k_ERemoteClientServiceGameStreaming;
    st.has_supported_services = 1; st.supported_services = st.enabled_services;
    st.has_remoteplay_active = 1; st.remoteplay_active = active_ && active_();
#ifdef _WIN32
    st.has_ostype = 1; st.ostype = 16; // Windows 10/11 64-bit
#else
    st.has_ostype = 1; st.ostype = -203; // Linux 64-bit
#endif
    st.has_is64bit = 1; st.is64bit = 1;
    st.n_users = 1; st.users = users;
    st.has_euniverse = 1; st.euniverse = 1;
    st.has_timestamp = 1; st.timestamp = static_cast<uint32_t>(std::time(nullptr));
    st.has_screen_locked = 1; st.screen_locked = 0;
    st.has_games_running = 1; st.games_running = 0;
    st.has_broadcasting_active = 1; st.broadcasting_active = 0;
    st.has_vr_active = 1; st.vr_active = 0;
    size_t blen = cmsg_remote_client_broadcast_status__get_packed_size(&st);
    std::vector<uint8_t> body(blen);
    cmsg_remote_client_broadcast_status__pack(&st, body.data());

    // Маркер AnySteamLink: Protobuf unknown field #199 (wire type 2 = bytes) "ASL1"
    const uint8_t asl_tag[] = {0xBA, 0x0C, 0x04, 'A', 'S', 'L', '1'};
    body.insert(body.end(), asl_tag, asl_tag + sizeof(asl_tag));
    return send_packet(to, k_ERemoteClientBroadcastMsgStatus, body.data(), body.size());
}

void DiscoveryServer::handle_packet(const sockaddr_in& from, const uint8_t* data, size_t len, bool discovery_only) {
    if (len < 16 || std::memcmp(data, kMagic, 8) != 0) return;
    uint32_t hlen = read_u32le(data + 8);
    if (hlen > len - 16) return;
    uint32_t blen = read_u32le(data + 12 + hlen);
    if (blen > len - 16 - hlen) return;
    const uint8_t* body = data + 16 + hlen;

    CMsgRemoteClientBroadcastHeader* hdr = cmsg_remote_client_broadcast_header__unpack(nullptr, hlen, data + 12);
    if (!hdr) return;
    uint64_t client_id = hdr->has_client_id ? hdr->client_id : (hdr->has_device_id_obsolete ? hdr->device_id_obsolete : 0);
    {
        std::lock_guard<std::mutex> lk(cfg_mtx_);
        if (client_id == cfg_.host_client_id) { cmsg_remote_client_broadcast_header__free_unpacked(hdr, nullptr); return; }
    }

    const auto type = hdr->msg_type;
    const bool has_type = hdr->has_msg_type;
    cmsg_remote_client_broadcast_header__free_unpacked(hdr, nullptr);
    if (!has_type) return;
    if (type == k_ERemoteClientBroadcastMsgDiscovery) {
        auto* probe = cmsg_remote_client_broadcast_discovery__unpack(nullptr, blen, body);
        if (!probe) return;
        cmsg_remote_client_broadcast_discovery__free_unpacked(probe, nullptr);
        answer_search(from, discovery_only ? steam_port : bound_port_);
        return;
    }
    if (discovery_only || !client_id) return;
    if (type == k_ERemoteDeviceStreamingRequest) {
        handle_stream(from, client_id, body, blen);
        return;
    }
    const bool pending = proof_ && proof_->device_id == client_id && same_endpoint(from, proof_->addr);
    if (type == k_ERemoteDeviceProofResponse) {
        if (!pending) {
            if (proof_ && proof_->addr.sin_addr.s_addr == from.sin_addr.s_addr)
                std::printf("[ASL/Stream] Ignored ProofResponse: device_match=%d port_match=%d\n",
                            proof_->device_id == client_id, proof_->addr.sin_port == from.sin_port);
            return;
        }
        auto* msg = cmsg_remote_device_proof_response__unpack(nullptr, blen, body);
        if (!msg) {
            proof_->answer.emplace(); // malformed response, not a legacy timeout
            finish_proof();
            return;
        }
        const bool matches = !msg->has_request_id || msg->request_id == proof_->request_id;
        if (matches) {
            auto& answer = proof_->answer.emplace();
            if (!msg->updated_secret && msg->response.len == 64)
                answer.assign(msg->response.data, msg->response.data + msg->response.len);
        }
        cmsg_remote_device_proof_response__free_unpacked(msg, nullptr);
        if (matches) finish_proof();
        else std::printf("[ASL/Stream] Ignored ProofResponse: wrong request id\n");
        return;
    }
    if (type == k_ERemoteDeviceStreamingCancelRequest) {
        auto* cancel = cmsg_remote_device_streaming_cancel_request__unpack(nullptr, blen, body);
        if (!cancel) return;
        const bool waiting = pending && cancel->request_id == proof_->request_id;
        if (waiting || (last_grant_ && client_id == last_grant_->device_id &&
                        same_endpoint(from, last_grant_->addr) && cancel->request_id == last_grant_->request_id)) {
            // A discovery datagram alone may not terminate an established session.
            const bool released = !waiting && cancel_pending_ && cancel_pending_(client_id);
            if (waiting) proof_.reset();
            if (released) last_grant_.reset();
            std::printf("[ASL/Stream] Cancel received id=%u (%s)\n", cancel->request_id,
                        waiting ? "proof canceled" : released ? "before Connect, port released" : "ignored");
            std::fflush(stdout);
        }
        cmsg_remote_device_streaming_cancel_request__free_unpacked(cancel, nullptr);
        return;
    }
    std::lock_guard lk(pin_mtx_);
    expire_pairing();
    auto matches = [&](const PendingPinRequest& r) {
        return client_id == r.device_id && same_endpoint(from, r.addr);
    };
    if (type == k_ERemoteDeviceAuthorizationCancelRequest) {
        if (pending_pin_ && matches(*pending_pin_)) pending_pin_.reset();
        if (candidate_ && matches(candidate_->request)) candidate_.reset();
        return;
    }
    if (type == k_ERemoteDeviceAuthorizationConfirmed) {
        auto* msg = cmsg_remote_device_authorization_confirmed__unpack(nullptr, blen, body);
        if (!msg) return;
        if (candidate_ && matches(candidate_->request)) {
            std::printf("[ASL/Stream] AuthorizationConfirmed result=%d\n", static_cast<int>(msg->result));
            if (msg->result != k_ERemoteDeviceAuthorizationSuccess) candidate_.reset();
        }
        cmsg_remote_device_authorization_confirmed__free_unpacked(msg, nullptr);
        return;
    }
    if (type != k_ERemoteDeviceAuthorizationRequest) return;
    auto* req = cmsg_remote_device_authorization_request__unpack(nullptr, blen, body);
    if (!req) return;
    CMsgRemoteDeviceAuthorizationResponse resp = CMSG_REMOTE_DEVICE_AUTHORIZATION_RESPONSE__INIT;
    resp.result = k_ERemoteDeviceAuthorizationDenied;
    if (req->has_auth_key && req->auth_key.len == 32) {
        PendingPinRequest pr{};
        pr.device_id = client_id;
        pr.request_id = req->request_id;
        pr.device_name = req->device_name ? req->device_name : "Steam Link";
        if (pr.device_name.size() > 96) pr.device_name.resize(96);
        for (char& c : pr.device_name) if (static_cast<unsigned char>(c) < 32) c = ' ';
        std::memcpy(pr.masked_key.data(), req->auth_key.data, 32);
        pr.addr = from;
        auto duplicate = [&](const PendingPinRequest& r) {
            return matches(r) && r.request_id == pr.request_id && r.masked_key == pr.masked_key;
        };
        if (candidate_ && duplicate(candidate_->request)) {
            const auto& reply = candidate_->response;
            send_packet(from, k_ERemoteDeviceAuthorizationResponse, reply.data(), reply.size());
            cmsg_remote_device_authorization_request__free_unpacked(req, nullptr);
            return;
        }
        const bool active = active_ && active_();
        // A client may start a new PIN transaction from a new port after cancel.
        // Keep other devices and any in-flight proof or stream protected.
        if (!active && !proof_ && candidate_ && candidate_->client.device_id == client_id &&
            candidate_->request.addr.sin_addr.s_addr == from.sin_addr.s_addr &&
            candidate_->request.masked_key != pr.masked_key)
            candidate_.reset();
        if (candidate_ || (pending_pin_ && !duplicate(*pending_pin_)) || active) {
            resp.result = k_ERemoteDeviceAuthorizationBusy;
        } else {
            if (!pending_pin_) {
                pr.ticket = next_ticket_++;
                pr.expires = Clock::now() + 60s;
                pending_pin_ = pr;
            }
            resp.result = k_ERemoteDeviceAuthorizationInProgress;
        }
    }
    cmsg_remote_device_authorization_request__free_unpacked(req, nullptr);
    std::vector<uint8_t> rb(cmsg_remote_device_authorization_response__get_packed_size(&resp));
    cmsg_remote_device_authorization_response__pack(&resp, rb.data());
    send_packet(from, k_ERemoteDeviceAuthorizationResponse, rb.data(), rb.size());
}

void DiscoveryServer::expire_pairing() {
    const auto now = Clock::now();
    if (pending_pin_ && pending_pin_->expires <= now) pending_pin_.reset();
    if (candidate_ && candidate_->request.expires <= now) candidate_.reset();
}

bool DiscoveryServer::authorize(const PairedClient& client, uint64_t pin_revision) {
    std::scoped_lock lk(pin_mtx_, cfg_mtx_);
    if (pin_revision != pin_revision_) return false;
    expire_pairing();
    if (candidate_ && candidate_->client.device_id == client.device_id &&
        candidate_->client.secret == client.secret) {
        HostConfig updated = cfg_;
        updated.upsert_client(client);
        if (!updated.save(cfg_path_)) return false;
        cfg_.paired_clients.swap(updated.paired_clients);
        candidate_.reset();
        return true;
    }
    const auto* saved = cfg_.find_client(client.device_id);
    return saved && saved->secret == client.secret;
}

bool DiscoveryServer::unpair(uint64_t id) {
    {
        std::scoped_lock lk(pin_mtx_, cfg_mtx_);
        if (!cfg_.find_client(id)) return false;
        HostConfig updated = cfg_;
        std::erase_if(updated.paired_clients, [id](const auto& c) { return c.device_id == id; });
        if (!updated.save(cfg_path_)) return false;
        cfg_.paired_clients.swap(updated.paired_clients);
        if (candidate_ && candidate_->client.device_id == id) candidate_.reset();
        if (pending_pin_ && pending_pin_->device_id == id) pending_pin_.reset();
    }
    if (revoke_) revoke_(id);
    return true;
}

bool DiscoveryServer::set_stream_pin(const std::string& pin) {
    std::lock_guard lk(cfg_mtx_);
    HostConfig updated = cfg_;
    if (!updated.set_stream_pin(pin) || !updated.save(cfg_path_)) return false;
    cfg_.stream_pin_enabled = updated.stream_pin_enabled;
    cfg_.stream_pin_salt = updated.stream_pin_salt;
    cfg_.stream_pin_hash = updated.stream_pin_hash;
    ++pin_revision_; // Invalidate pending proofs and grants, even when enabling a PIN for the first time.
    return true;
}

bool DiscoveryServer::stream_pin_ok(const PairedClient& client, const uint8_t* field, size_t field_len,
                                    uint32_t request_id) {
    {
        std::lock_guard lk(cfg_mtx_);
        if (!cfg_.stream_pin_enabled) return true;
    }
    const auto now = Clock::now();
    const char* outcome = "required";
    bool ok = false;
    if (now < pin_locked_until_) {
        outcome = "locked, retry later";
    } else if (field_len) {
        std::string pin;
        const bool opened = open_stream_pin(client.secret, {field, field_len}, pin);
        {
            std::lock_guard lk(cfg_mtx_);
            ok = opened && cfg_.stream_pin_matches(pin);
        }
        // Clients repeat a request every few seconds with a fresh IV. Count
        // each distinct attempt once: request id plus a digest of the guess.
        std::vector<uint8_t> attempt(4 + IHS_CRYPTO_SHA256_SIZE);
        for (int i = 0; i < 4; ++i) attempt[i] = uint8_t(request_id >> (8 * i));
        if (!opened || IHS_CryptoSHA256(reinterpret_cast<const uint8_t*>(pin.data()), pin.size(),
                                        attempt.data() + 4) != 0)
            attempt.resize(4);
        std::fill(pin.begin(), pin.end(), '\0');
        if (ok) {
            pin_failures_ = 0;
            last_rejected_pin_.clear();
            outcome = "accepted";
        } else {
            outcome = "rejected";
            // Five attempts, then 30 seconds of PINRequired without checking.
            if (attempt != last_rejected_pin_ && ++pin_failures_ >= 5) {
                pin_failures_ = 0;
                pin_locked_until_ = now + 30s;
            }
            last_rejected_pin_ = std::move(attempt);
        }
    }
    std::printf("[ASL/Stream] Connection PIN id=%u %s\n", request_id, outcome);
    std::fflush(stdout);
    return ok;
}

void DiscoveryServer::send_proof_request() {
    auto& pending = *proof_;
    CMsgRemoteDeviceProofRequest msg = CMSG_REMOTE_DEVICE_PROOF_REQUEST__INIT;
    msg.has_request_id = 1;
    msg.request_id = pending.request_id;
    msg.challenge = {pending.challenge.size(), pending.challenge.data()};
    msg.has_update_secret = 1;
    msg.update_secret = 0;
    std::vector<uint8_t> body(cmsg_remote_device_proof_request__get_packed_size(&msg));
    cmsg_remote_device_proof_request__pack(&msg, body.data());
    const bool sent = send_packet(pending.addr, k_ERemoteDeviceProofRequest, body.data(), body.size());
    std::printf("[ASL/Stream] ProofRequest id=%u %s\n", msg.request_id, sent ? "sent" : "failed");
    std::fflush(stdout);
}

void DiscoveryServer::finish_proof() {
    auto pending = std::move(*proof_);
    proof_.reset();
    handle_stream(pending.addr, pending.device_id, pending.request.data(), pending.request.size(), &pending);
}

void DiscoveryServer::handle_stream(const sockaddr_in& from, uint64_t id, const uint8_t* body, size_t len,
                                    const PendingProof* completed) {
    auto* req = cmsg_remote_device_streaming_request__unpack(nullptr, len, body);
    if (!req) return;
    std::optional<PairedClient> pc;
    uint64_t pin_revision;
    {
        std::scoped_lock lk(pin_mtx_, cfg_mtx_);
        expire_pairing();
        pin_revision = pin_revision_;
        if (req->has_client_id && req->client_id != cfg_.host_client_id) {
            cmsg_remote_device_streaming_request__free_unpacked(req, nullptr);
            return;
        }
        const Bytes token{req->device_token.data, req->device_token.len};
        if (candidate_ && candidate_->client.device_id == id &&
            candidate_->request.addr.sin_addr.s_addr == from.sin_addr.s_addr &&
            valid_device_token(candidate_->client.secret, id, token)) {
            pc = candidate_->client;
        } else if (auto* saved = cfg_.find_client(id); saved && valid_device_token(saved->secret, id, token)) {
            pc = *saved;
        }
    }
    CMsgRemoteDeviceStreamingResponse resp = CMSG_REMOTE_DEVICE_STREAMING_RESPONSE__INIT;
    resp.request_id = req->request_id;
    uint8_t enc_key[64]{};
    size_t enc_len = sizeof(enc_key);
    bool udp = !req->n_supported_transport;
    for (size_t i = 0; i < req->n_supported_transport; ++i)
        udp |= req->supported_transport[i] == k_EStreamTransportUDP;
    if (!completed) {
        char ip[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
        const auto transport = [&](size_t i) {
            return i < req->n_supported_transport ? static_cast<int>(req->supported_transport[i]) : -1;
        };
        std::printf("[ASL/Stream] Request id=%u from %s:%u net_test=%d desktop=%d udp=%d "
                    "transports=%zu first=%d second=%d\n",
                    req->request_id, ip, ntohs(from.sin_port), req->network_test, req->stream_desktop,
                    udp, req->n_supported_transport, transport(0), transport(1));
    } else {
        // Some clients omit ProofResponse. The encrypted session key and the
        // subsequent HMAC are mandatory in both cases. Never accept a bad proof.
        if (completed->answer && pc && !valid_device_proof(pc->secret, completed->challenge, *completed->answer))
            pc.reset();
        std::printf("[ASL/Stream] Proof id=%u %s\n", req->request_id,
                    !pc ? "rejected" : completed->answer ? "verified" : "no reply, awaiting session HMAC");
    }
    if (!pc) {
        resp.result = k_ERemoteDeviceStreamingUnauthorized;
    } else if (!req->network_test && req->has_enable_video_streaming && !req->enable_video_streaming) {
        resp.result = k_ERemoteDeviceStreamingFailed;
    } else if (!udp) {
        resp.result = k_ERemoteDeviceStreamingTransportUnavailable;
    } else if (completed && completed->pin_revision != pin_revision) {
        resp.result = k_ERemoteDeviceStreamingPINRequired;
    } else if (!completed && !req->network_test &&
               !stream_pin_ok(*pc, req->has_pin ? req->pin.data : nullptr, req->has_pin ? req->pin.len : 0,
                              req->request_id)) {
        // Steam Link asks the user and repeats the request with the encrypted PIN.
        resp.result = k_ERemoteDeviceStreamingPINRequired;
    } else if (active_ && active_()) {
        if (last_grant_ && last_grant_->device_id == id && last_grant_->request_id == req->request_id &&
            same_endpoint(last_grant_->addr, from)) {
            const auto& reply = last_grant_->response;
            const bool sent = send_packet(from, k_ERemoteDeviceStreamingResponse, reply.data(), reply.size());
            std::printf("[ASL/Stream] Repeat response id=%u %s\n", req->request_id, sent ? "sent" : "failed");
            std::fflush(stdout);
            cmsg_remote_device_streaming_request__free_unpacked(req, nullptr);
            return;
        }
        resp.result = k_ERemoteDeviceStreamingBusy;
    } else if (!completed) {
        if (!proof_) {
            PendingProof pending{from, id, req->request_id, Clock::now() + 1200ms, {body, body + len}, {}, {}, pin_revision};
            if (IHS_CryptoRandomBytes(pending.challenge.data(), pending.challenge.size()) == 0)
                proof_ = std::move(pending);
        }
        if (proof_ && proof_->device_id == id && proof_->request_id == req->request_id &&
            same_endpoint(from, proof_->addr)) {
            send_proof_request();
            cmsg_remote_device_streaming_request__free_unpacked(req, nullptr);
            return;
        }
        resp.result = proof_ ? k_ERemoteDeviceStreamingBusy : k_ERemoteDeviceStreamingFailed;
    } else {
        IncomingStreamSession sess{};
        sess.device_id = id;
        sess.device_name = pc->name;
        sess.client_addr = from;
        sess.max_w = req->maximum_resolution_x;
        sess.max_h = req->maximum_resolution_y;
        sess.fps_num = req->maximum_framerate_numerator;
        sess.fps_den = req->has_maximum_framerate_denominator ? req->maximum_framerate_denominator : 1;
        sess.network_test = req->network_test;
        sess.enable_input = req->enable_input_streaming;
        sess.audio_channels = !req->enable_audio_streaming ? 0 : audio_channel_limit(req->audio_channel_count);
        sess.authorize = [this, client = *pc, pin_revision]() { return authorize(client, pin_revision); };
        resp.result = k_ERemoteDeviceStreamingFailed;
        // Use a 16-byte session key on the compatibility path. The long-term
        // pairing secret and authentication HMAC stay 32 bytes in both modes.
        sess.session_key.resize(completed->answer ? 32 : 16);
        if (on_stream_ && IHS_CryptoRandomBytes(sess.session_key.data(), sess.session_key.size()) == 0 &&
            IHS_CryptoSymmetricEncrypt(sess.session_key.data(), sess.session_key.size(),
                                       pc->secret.data(), pc->secret.size(), enc_key, &enc_len) == 0) {
            if (const auto port = on_stream_(sess)) {
                resp.result = k_ERemoteDeviceStreamingSuccess;
                resp.has_port = 1; resp.port = port;
                resp.has_transport = 1; resp.transport = k_EStreamTransportUDP;
                resp.has_encrypted_session_key = 1;
                resp.encrypted_session_key = {enc_len, enc_key};
            }
        }
    }
    cmsg_remote_device_streaming_request__free_unpacked(req, nullptr);
    std::vector<uint8_t> rb(cmsg_remote_device_streaming_response__get_packed_size(&resp));
    cmsg_remote_device_streaming_response__pack(&resp, rb.data());
    if (resp.result == k_ERemoteDeviceStreamingSuccess) {
        last_grant_ = LastGrant{from, id, resp.request_id, rb};
        std::lock_guard lk(pin_mtx_);
        pending_pin_.reset();
    }
    const bool sent = send_packet(from, k_ERemoteDeviceStreamingResponse, rb.data(), rb.size());
    std::printf("[ASL/Stream] Response id=%u result=%d port=%u %s encrypted_bytes=%zu\n",
                resp.request_id, static_cast<int>(resp.result), resp.port, sent ? "sent" : "failed",
                resp.encrypted_session_key.len);
    std::fflush(stdout);
}

bool DiscoveryServer::submit_pin(const std::string& pin, uint64_t ticket) {
    if (pin.size() != 4 || pin.find_first_not_of("0123456789") != std::string::npos) return false;
    std::lock_guard lock(pin_mtx_);
    expire_pairing();
    if (!pending_pin_ || pending_pin_->ticket != ticket) return false;
    auto pr = *pending_pin_;
    pending_pin_.reset();
    uint8_t pin_hash[32]{}, cli_pub[32]{}, host_priv[32]{}, host_pub[32]{}, shared[32]{}, masked_host[32]{};
    if (IHS_CryptoSHA256(reinterpret_cast<const uint8_t*>(pin.data()), pin.size(), pin_hash) != 0) return false;
    for (int i = 0; i < 32; ++i) cli_pub[i] = pr.masked_key[i] ^ pin_hash[i];
    if (IHS_CryptoRandomBytes(host_priv, 32) != 0 ||
        IHS_CryptoX25519PublicKey(host_priv, host_pub) != 0 ||
        IHS_CryptoKeyExchange(host_priv, cli_pub, shared) != 0) return false;
    for (int i = 0; i < 32; ++i) masked_host[i] = host_pub[i] ^ pin_hash[i];

    uint8_t id_le[8]{}, enc_tok[64]{};
    size_t tok_len = sizeof(enc_tok);
    for (int i = 0; i < 8; ++i) id_le[i] = static_cast<uint8_t>((pr.device_id >> (i * 8)) & 0xFF);
    if (IHS_CryptoSymmetricEncrypt(id_le, 8, shared, 32, enc_tok, &tok_len) != 0) return false;

    uint64_t sid = 0;
    {
        std::lock_guard<std::mutex> lk(cfg_mtx_);
        sid = cfg_.host_steam_id;
    }

    CMsgRemoteDeviceAuthorizationResponse resp = CMSG_REMOTE_DEVICE_AUTHORIZATION_RESPONSE__INIT;
    resp.result = k_ERemoteDeviceAuthorizationSuccess;
    resp.has_steamid = 1; resp.steamid = sid;
    resp.has_auth_key = 1; resp.auth_key.data = masked_host; resp.auth_key.len = 32;
    resp.has_device_token = 1; resp.device_token.data = enc_tok; resp.device_token.len = tok_len;
    std::vector<uint8_t> rb(cmsg_remote_device_authorization_response__get_packed_size(&resp));
    cmsg_remote_device_authorization_response__pack(&resp, rb.data());
    // An incorrect PIN also produces an X25519 result. Keep the old pairing until
    // the session HMAC proves that both endpoints derived the same key.
    PairedClient pc{pr.device_id, pr.device_name};
    std::memcpy(pc.secret.data(), shared, 32);
    pr.expires = Clock::now() + 60s;
    candidate_ = Candidate{pr, pc, rb};
    send_packet(pr.addr, k_ERemoteDeviceAuthorizationResponse, rb.data(), rb.size());
    return true;
}

void DiscoveryServer::cancel_pin(uint64_t ticket) {
    std::lock_guard<std::mutex> lk(pin_mtx_);
    if (!pending_pin_ || pending_pin_->ticket != ticket) return;
    CMsgRemoteDeviceAuthorizationResponse resp = CMSG_REMOTE_DEVICE_AUTHORIZATION_RESPONSE__INIT;
    resp.result = k_ERemoteDeviceAuthorizationDenied;
    std::vector<uint8_t> rb(cmsg_remote_device_authorization_response__get_packed_size(&resp));
    cmsg_remote_device_authorization_response__pack(&resp, rb.data());
    send_packet(pending_pin_->addr, k_ERemoteDeviceAuthorizationResponse, rb.data(), rb.size());
    pending_pin_.reset();
}

void DiscoveryServer::answer_search(const sockaddr_in& from, uint16_t port) {
    ++searches_;
    const bool sent = send_status(from);
    if (sent) ++replies_;
    // Keep answering every search even if the same client changes its source port.
    auto& log = search_log_[port == steam_port ? 0 : 1];
    const auto now = Clock::now();
    if (sent && log.ip == from.sin_addr.s_addr && now < log.next) return;
    log = {from.sin_addr.s_addr, now + 10s};
    char ip[INET_ADDRSTRLEN]{};
    inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
    std::printf("[ASL/Discovery] Search %s:%u via UDP %u, reply from %u %s\n",
                ip, ntohs(from.sin_port), port,
                bound_port_, sent ? "sent" : "failed");
    std::fflush(stdout);
}

void DiscoveryServer::worker_loop(int search_pipe) {
#ifndef _WIN32
    bool helper_ready = false;
    BroadcastListeners shared;
    auto next_broadcast = Clock::time_point::min();
    DiscoveryProcess companion;
    std::unique_ptr<DiscoveryProcess> manual_helper;
    bool attempted = search_pipe >= 0;
    auto deadline = Clock::now() + 3s;
    auto drop_helper = [&] {
        search_pipe = -1;
        helper_ready = false;
        manual_helper.reset();
        companion.stop();
        next_broadcast = Clock::time_point::min();
        search_mode_ = SearchMode::Checking;
    };
    const bool standalone = bound_port_ == steam_port;
    uint8_t buf[4096];
    while (running_.load()) {
        auto now = Clock::now();
        if (search_pipe < 0) {
            std::lock_guard lock(helper_mtx_);
            if (requested_helper_) {
                manual_helper = std::move(requested_helper_);
                search_pipe = std::exchange(requested_pipe_, -1);
                attempted = true;
                deadline = now + 3s;
                next_broadcast = Clock::time_point::min();
                search_mode_ = SearchMode::Waiting;
                shared.update({});
            }
        }
        if (proof_ && now >= proof_->deadline) finish_proof();
        if (search_pipe >= 0 && search_mode_ != SearchMode::Helper && now >= deadline) {
            std::fprintf(stderr, "[ASL/Discovery] No ready signal from helper within 3 seconds\n");
            drop_helper();
        }
        if (now >= next_broadcast) {
            { std::lock_guard lk(pin_mtx_); expire_pairing(); }
            auto destinations = broadcast_destinations();
            if (!standalone && search_pipe < 0) {
                shared.update(destinations);
                if (shared.sockets().empty() && helper_path_ && !attempted) {
                    attempted = true;
                    search_pipe = companion.start(helper_path_());
                    deadline = now + 3s;
                }
            }
            SearchMode mode = SearchMode::DirectFree;
            if (standalone) mode = SearchMode::Standalone;
            else if (search_pipe >= 0) mode = helper_ready ? SearchMode::Helper : SearchMode::Waiting;
            else if (!shared.sockets().empty()) mode = SearchMode::Shared;
            else if (shared.last_error() == EADDRINUSE) mode = SearchMode::DirectBusy;
            else if (shared.last_error()) mode = SearchMode::Error;
            if (search_mode_.exchange(mode) != mode || next_broadcast == Clock::time_point::min()) {
                const char* message = "";
                switch (mode) {
                case SearchMode::DirectFree:
                    message = "free, reserved for Steam. Use --standalone with Steam closed or --with-steam";
                    break;
                case SearchMode::DirectBusy:
                    message = "in use, broadcast sharing refused. Run ./anysteamlink --with-steam";
                    break;
                case SearchMode::Error: message = std::strerror(shared.last_error()); break;
                case SearchMode::Shared: message = "broadcast only"; break;
                case SearchMode::Standalone: message = "standalone"; break;
                case SearchMode::Waiting: message = "waiting for helper"; break;
                case SearchMode::Helper: message = "broadcast helper ready"; break;
                case SearchMode::Checking: break;
                }
                std::printf("[ASL/Discovery] UDP 27036: %s\n", message);
                std::fflush(stdout);
            }
            for (auto& dst : destinations) send_status(dst);
            next_broadcast = now + 1500ms;
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sock_, &rfds);
        int highest = sock_;
        if (search_pipe >= 0) {
            FD_SET(search_pipe, &rfds);
            highest = std::max(highest, search_pipe);
        }
        for (auto s : shared.sockets()) {
            FD_SET(s.fd, &rfds);
            highest = std::max(highest, s.fd);
        }
        timeval tv{0, 150000};
        if (select(highest + 1, &rfds, nullptr, nullptr, &tv) <= 0) continue;
        auto receive = [&](int fd) {
            if (!FD_ISSET(fd, &rfds)) return;
            sockaddr_in from{};
            socklen_t flen = sizeof(from);
            ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &flen);
            if (n > 0) handle_packet(from, buf, static_cast<size_t>(n), fd != sock_);
        };
        if (search_pipe >= 0 && FD_ISSET(search_pipe, &rfds)) {
            SearchEndpoint addr{};
            const auto n = read(search_pipe, &addr, sizeof(addr));
            if (n < 0 && errno == EINTR) continue;
            if (n != sizeof(addr) || addr.reserved || (!helper_ready && (addr.ip || addr.port))) {
                std::fprintf(stderr, "[ASL/Discovery] Helper disconnected, trying shared broadcast\n");
                drop_helper();
            } else if (!helper_ready) {
                helper_ready = true;
                search_mode_ = SearchMode::Helper;
                std::printf("[ASL/Discovery] UDP 27036: broadcast helper ready\n");
                std::fflush(stdout);
            } else if (ntohs(addr.port) >= 1024 && addr.ip && addr.ip != INADDR_BROADCAST) {
                sockaddr_in peer{};
                peer.sin_family = AF_INET;
                peer.sin_addr.s_addr = addr.ip;
                peer.sin_port = addr.port;
                answer_search(peer, steam_port);
            }
        }
        receive(sock_);
        for (auto s : shared.sockets()) receive(s.fd);
    }
#else
    (void)search_pipe;
    const bool standalone = bound_port_ == steam_port;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    bool pipe_ready = false;
    Socket fallback_sock = -1;
    auto close_fallback = [&] {
        if (fallback_sock >= 0) {
            close_socket(fallback_sock);
            fallback_sock = -1;
        }
    };
    auto close_pipe = [&] {
        if (pipe != INVALID_HANDLE_VALUE) {
            CloseHandle(pipe);
            pipe = INVALID_HANDLE_VALUE;
        }
        pipe_ready = false;
    };

    auto next = Clock::time_point::min();
    while (running_) {
        const auto now = Clock::now();
        if (proof_ && now >= proof_->deadline) finish_proof();
        if (now >= next) {
            { std::lock_guard lock(pin_mtx_); expire_pairing(); }
            if (!standalone && pipe == INVALID_HANDLE_VALUE) {
                pipe = CreateFileW(L"\\\\.\\pipe\\AnySteamLinkDiscovery", GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
                if (pipe != INVALID_HANDLE_VALUE) {
                    close_fallback();
                } else if (fallback_sock < 0) {
                    Socket s = socket(AF_INET, datagram_flags, 0);
                    if (s >= 0 && selectable_socket(s)) {
                        int one = 1;
                        setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
                        sockaddr_in baddr{};
                        baddr.sin_family = AF_INET;
                        baddr.sin_port = htons(steam_port);
                        if (bind(s, reinterpret_cast<sockaddr*>(&baddr), sizeof(baddr)) == 0)
                            fallback_sock = s;
                        else
                            close_socket(s);
                    } else if (s >= 0) {
                        close_socket(s);
                    }
                }
            }

            SearchMode mode = SearchMode::DirectBusy;
            if (standalone) mode = SearchMode::Standalone;
            else if (pipe != INVALID_HANDLE_VALUE) mode = pipe_ready ? SearchMode::Helper : SearchMode::Waiting;
            else if (fallback_sock >= 0) mode = SearchMode::Shared;
            if (search_mode_.exchange(mode) != mode || next == Clock::time_point::min()) {
                const char* msg = mode == SearchMode::Standalone ? "standalone"
                                : mode == SearchMode::Helper ? "broadcast helper ready"
                                : mode == SearchMode::Waiting ? "waiting for discovery service"
                                : mode == SearchMode::Shared ? "steam closed, listening on 27036"
                                : "in use, start AnySteamLinkDiscovery service";
                std::printf("[ASL/Discovery] UDP 27036: %s\n", msg);
                std::fflush(stdout);
            }

            std::vector<uint32_t> targets{INADDR_BROADCAST};
            ULONG bytes=0;
            if (GetAdaptersInfo(nullptr,&bytes)==ERROR_BUFFER_OVERFLOW && bytes>0) {
                std::vector<unsigned char> buf(bytes);
                auto* adapters=reinterpret_cast<IP_ADAPTER_INFO*>(buf.data());
                if (GetAdaptersInfo(adapters,&bytes)==ERROR_SUCCESS) {
                    for (auto* it=adapters; it; it=it->Next) {
                        for (auto* addr=&it->IpAddressList; addr; addr=addr->Next) {
                            in_addr ip{}, mask{};
                            if (inet_pton(AF_INET, addr->IpAddress.String, &ip)==1 &&
                                inet_pton(AF_INET, addr->IpMask.String, &mask)==1 &&
                                ip.s_addr!=0 && mask.s_addr!=0) {
                                const uint32_t bcast = (ip.s_addr & mask.s_addr) | ~mask.s_addr;
                                if (std::find(targets.begin(), targets.end(), bcast)==targets.end())
                                    targets.push_back(bcast);
                            }
                        }
                    }
                }
            }
            for (uint32_t bcast : targets) {
                sockaddr_in address{};
                address.sin_family=AF_INET;
                address.sin_addr.s_addr=bcast;
                address.sin_port=htons(steam_port);
                send_status(address);
            }
            next=now+1500ms;
        }

        if (pipe != INVALID_HANDLE_VALUE) {
            DWORD avail = 0;
            if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr)) {
                close_pipe();
                next = Clock::time_point::min();
            } else {
                while (avail >= sizeof(SearchEndpoint)) {
                    SearchEndpoint ep{};
                    DWORD got = 0;
                    if (!ReadFile(pipe, &ep, sizeof(ep), &got, nullptr) || got != sizeof(ep)) {
                        close_pipe();
                        next = Clock::time_point::min();
                        break;
                    }
                    avail -= sizeof(SearchEndpoint);
                    if (ep.ip == 0 && ep.port == 0) {
                        if (!pipe_ready) {
                            pipe_ready = true;
                            search_mode_ = SearchMode::Helper;
                            std::printf("[ASL/Discovery] UDP 27036: broadcast helper ready\n");
                            std::fflush(stdout);
                        }
                    } else if (pipe_ready) {
                        sockaddr_in peer{};
                        peer.sin_family = AF_INET;
                        peer.sin_addr.s_addr = ep.ip;
                        peer.sin_port = ep.port;
                        answer_search(peer, steam_port);
                    }
                }
            }
        }

        fd_set readers;
        FD_ZERO(&readers);
        FD_SET(sock_,&readers);
        if (fallback_sock >= 0) FD_SET(fallback_sock, &readers);
        timeval timeout{0, 50000};
        if (select(0,&readers,nullptr,nullptr,&timeout)<=0) continue;
        auto drain_sock = [&](Socket fd, bool search_only) {
            if (fd < 0 || !FD_ISSET(fd, &readers)) return;
            uint8_t packet[4096];
            sockaddr_in from{};
            int length=sizeof(from);
            const int count=recvfrom(fd,packet,sizeof(packet),0,reinterpret_cast<sockaddr*>(&from),&length);
            if (count>0) handle_packet(from,packet,size_t(count),search_only);
        };
        drain_sock(sock_, false);
        drain_sock(fallback_sock, true);
    }
    close_pipe();
    close_fallback();
#endif
    search_mode_ = SearchMode::Checking;
}

} // namespace asl
