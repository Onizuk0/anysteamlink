#pragma once
#include <atomic>

enum class Fault { None, VideoDrop, AudioDrop, Reorder, Permanent, Fec, Control, Burst, Pressure };
struct NetworkFaults {
    Fault mode{};
    bool ignore_proof = false, corrupt_proof = false;
    std::atomic<int> proof_requests{}, proof_responses{};
    std::atomic<int> replies{}, result{-1}, encrypted_bytes{}, auth_version{};
    bool share_steam = false;
    int search_writer = -1;
    bool standard_only = false;
    std::atomic<int> tos{}, priority{};
    std::atomic<int> dropped{}, retransmitted{}, nacks{}, lost{}, reordered{}, fec_packets{}, keyframes{};
};
extern NetworkFaults network;
