#pragma once
#include "core/config.hpp"
#include <array>
#include <chrono>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include "protocol/socket.hpp"

namespace asl {

class DiscoveryProcess;

struct PendingPinRequest {
    uint64_t device_id = 0;
    uint32_t request_id = 0;
    std::string device_name;
    std::array<uint8_t, 32> masked_key{};
    sockaddr_in addr{};
    std::chrono::steady_clock::time_point expires;
    uint64_t ticket = 0;
};

struct IncomingStreamSession {
    uint64_t device_id = 0;
    std::string device_name;
    sockaddr_in client_addr{};
    std::vector<uint8_t> session_key;
    int max_w = 0, max_h = 0;
    int fps_num = 0, fps_den = 1;
    bool network_test = false;
    bool enable_input = true;
    int audio_channels = 2;
    // Called only after the client proves possession of the fresh session key.
    std::function<bool()> authorize;
};

class DiscoveryServer {
public:
    DiscoveryServer(HostConfig& cfg, std::mutex& cfg_mtx, std::string cfg_path);
    ~DiscoveryServer();

    // Optional, borrowed pipe from the Linux discovery companion.
    bool start(int search_pipe = -1);
    void stop();
    enum class SearchMode { Checking, DirectFree, DirectBusy, Error, Waiting, Helper, Shared, Standalone };
    SearchMode search_mode() const { return search_mode_.load(); }
    bool online() const { return running_.load(); }
    bool standard_search() const {
        auto m = search_mode();
        return m == SearchMode::Shared || m == SearchMode::Standalone || m == SearchMode::Helper;
    }
    void set_discovery_helper(std::function<std::string()> path) { helper_path_ = std::move(path); }
    bool enable_steam_search(std::unique_ptr<DiscoveryProcess> receiver, int search_pipe);
    bool steam_search_starting() const;
    unsigned searches() const { return searches_.load(); }
    unsigned replies() const { return replies_.load(); }

    std::optional<PendingPinRequest> pending_pin() const;
    bool submit_pin(const std::string& pin_4digits, uint64_t ticket);
    bool unpair(uint64_t device_id);
    // Empty disables the connection PIN. Saves the configuration.
    bool set_stream_pin(const std::string& pin);
    void set_session_hooks(std::function<bool()> active, std::function<void(uint64_t)> revoke,
                           std::function<bool(uint64_t)> cancel_pending) {
        cancel_pending_ = std::move(cancel_pending);
        active_ = std::move(active);
        revoke_ = std::move(revoke);
    }
    void cancel_pin(uint64_t ticket);

    void set_on_stream_request(std::function<uint16_t(const IncomingStreamSession&)> cb) {
        on_stream_ = std::move(cb);
    }

private:
    void worker_loop(int search_pipe);
    void answer_search(const sockaddr_in& from, uint16_t port);
    void expire_pairing();
    bool authorize(const PairedClient& client, uint64_t pin_revision);
    uint64_t pin_revision_ = 0; // Protected by cfg_mtx_ along with the saved PIN.
    // Owned by the discovery worker. Revalidate the original request after the
    // round trip so unpair, PIN expiration and changes of key take effect.
    struct PendingProof {
        sockaddr_in addr;
        uint64_t device_id;
        uint32_t request_id;
        std::chrono::steady_clock::time_point deadline;
        std::vector<uint8_t> request;
        std::array<uint8_t, 32> challenge{};
        std::optional<std::vector<uint8_t>> answer;
        uint64_t pin_revision;
    };
    std::optional<PendingProof> proof_;
    void send_proof_request();
    void finish_proof();
    void handle_stream(const sockaddr_in& from, uint64_t id, const uint8_t* body, size_t len,
                       const PendingProof* completed = nullptr);
    bool send_packet(const sockaddr_in& to, int msg_type, const uint8_t* body, size_t body_len);
    bool send_status(const sockaddr_in& to);
    void handle_packet(const sockaddr_in& from, const uint8_t* data, size_t len, bool discovery_only);

    HostConfig& cfg_;
    std::mutex& cfg_mtx_;
    std::string cfg_path_;
    Socket sock_ = -1;
    uint16_t bound_port_ = 0;
    std::atomic<bool> running_{false};
    std::atomic<SearchMode> search_mode_{SearchMode::Checking};
    std::function<std::string()> helper_path_;
    mutable std::mutex helper_mtx_;
    std::unique_ptr<DiscoveryProcess> requested_helper_;
    int requested_pipe_ = -1;
    std::atomic<unsigned> searches_{0}, replies_{0};
    struct SearchLog {
        uint32_t ip = 0;
        std::chrono::steady_clock::time_point next{};
    };
    std::array<SearchLog, 2> search_log_{}; // standard and direct discovery
    std::thread worker_;
    mutable std::mutex pin_mtx_;
    std::optional<PendingPinRequest> pending_pin_;
    uint64_t next_ticket_ = 1;
    struct Candidate {
        PendingPinRequest request;
        PairedClient client;
        std::vector<uint8_t> response;
    };
    std::optional<Candidate> candidate_;
    std::function<bool()> active_;
    std::function<void(uint64_t)> revoke_;
    std::function<bool(uint64_t)> cancel_pending_;
    // A lost StreamingResponse must not create a second session.
    struct LastGrant {
        sockaddr_in addr;
        uint64_t device_id;
        uint32_t request_id;
        std::vector<uint8_t> response;
    };
    std::optional<LastGrant> last_grant_;
    // Worker-owned brute-force throttle for the connection PIN.
    bool stream_pin_ok(const PairedClient& client, const uint8_t* field, size_t field_len, uint32_t request_id);
    unsigned pin_failures_ = 0;
    std::vector<uint8_t> last_rejected_pin_;
    std::chrono::steady_clock::time_point pin_locked_until_{};
    std::function<uint16_t(const IncomingStreamSession&)> on_stream_;
};

} // namespace asl
