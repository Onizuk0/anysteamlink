// In-memory discovery transport. A PIN change must invalidate both an
// outstanding proof and a granted connection awaiting session authentication.
#include "network_faults.hpp"
#include "protocol/discovery_server.hpp"
#include "protobuf/discovery.pb-c.h"
extern "C" {
#include "crypto.h"
}
#include <cstdio>
#include <cstdlib>
#include <filesystem>

using namespace std::chrono_literals;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #x); std::abort(); } } while (0)

int main() {
    char dir[] = "/tmp/asl-pin-XXXXXX";
    CHECK(mkdtemp(dir));
    asl::HostConfig cfg;
    cfg.ensure_defaults();
    asl::PairedClient client{42, "Test", {}};
    CHECK(IHS_CryptoRandomBytes(client.secret.data(), client.secret.size()) == 0);
    cfg.upsert_client(client);
    std::mutex mutex;
    asl::DiscoveryServer server(cfg, mutex, std::string(dir) + "/host.ini");
    std::function<bool()> authorize;
    server.set_on_stream_request([&](const auto& request) {
        authorize = request.authorize;
        return 27048;
    });
    network.ignore_proof = true; // Exercise the legacy client timeout path.
    CHECK(server.start());
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(fd >= 0 && bind(fd, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)) == 0);
    dst.sin_port = htons(cfg.discovery_port);

    CMsgRemoteClientBroadcastHeader header = CMSG_REMOTE_CLIENT_BROADCAST_HEADER__INIT;
    header.has_client_id = header.has_msg_type = true;
    header.client_id = client.device_id;
    header.msg_type = k_ERemoteDeviceStreamingRequest;
    uint8_t id[8]{42}, token[32];
    size_t length = sizeof(token);
    CHECK(IHS_CryptoSymmetricEncrypt(id, sizeof(id), client.secret.data(), client.secret.size(), token, &length) == 0);
    CMsgRemoteDeviceStreamingRequest request = CMSG_REMOTE_DEVICE_STREAMING_REQUEST__INIT;
    request.has_device_token = true;
    request.device_token = {length, token};
    auto connect = [&](int n) {
        request.request_id = n;
        std::vector<uint8_t> bytes{0xff, 0xff, 0xff, 0xff, 0x21, 0x4c, 0x5f, 0xa0};
        for (auto* msg : {&header.base, &request.base}) {
            const auto size = protobuf_c_message_get_packed_size(msg);
            for (int i = 0; i < 4; ++i) bytes.push_back(uint8_t(size >> (8 * i)));
            const auto offset = bytes.size();
            bytes.resize(offset + size);
            protobuf_c_message_pack(msg, bytes.data() + offset);
        }
        CHECK(sendto(fd, bytes.data(), bytes.size(), 0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)) == ssize_t(bytes.size()));
    };
    auto wait = [](const std::atomic<int>& counter, int expected) {
        for (int i = 0; i < 300 && counter < expected; ++i) std::this_thread::sleep_for(10ms);
        CHECK(counter == expected);
    };
    connect(1);
    wait(network.proof_requests, 1);
    CHECK(server.set_stream_pin("1234"));
    wait(network.replies, 1);
    CHECK(network.result == k_ERemoteDeviceStreamingPINRequired && !authorize);
    CHECK(server.set_stream_pin(""));
    connect(2);
    wait(network.replies, 2);
    CHECK(network.result == k_ERemoteDeviceStreamingSuccess && authorize && authorize());
    CHECK(server.set_stream_pin("5678"));
    CHECK(!authorize());
    server.stop();
    close(fd);
    std::filesystem::remove_all(dir);
}
