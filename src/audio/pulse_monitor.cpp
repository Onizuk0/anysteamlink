#include "audio/audio.hpp"
#include <pulse/pulseaudio.h>
#include <chrono>
#include <algorithm>
#include <thread>
#include <cstdio>
#include <memory>
#include <string>

namespace asl {
// A session owns its loop. No blocking read survives a disconnect or a suspended sink.
void capture_monitor(int channels, const std::atomic<bool>& running, const AudioConsumer& consume) {
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    if (!running || (!channels || audio_channel_limit(channels) != channels))
        return;
    std::string sink, monitor;
    std::unique_ptr<pa_mainloop, decltype(&pa_mainloop_free)> loop(pa_mainloop_new(), pa_mainloop_free);
    if (!loop)
        return;
    auto release_context = [](pa_context* c) {
        pa_context_disconnect(c);
        pa_context_unref(c);
    };
    std::unique_ptr<pa_context, decltype(release_context)> ctx(
        pa_context_new(pa_mainloop_get_api(loop.get()), "AnySteamLink"), release_context);
    if (!ctx || pa_context_connect(ctx.get(), nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0)
        return;
    auto poll = [&]() {
        if (!running || pa_mainloop_iterate(loop.get(), 0, nullptr) < 0 ||
            !PA_CONTEXT_IS_GOOD(pa_context_get_state(ctx.get())))
            return false;
        std::this_thread::sleep_for(2ms);
        return true;
    };
    auto deadline = Clock::now() + 3s;
    while (pa_context_get_state(ctx.get()) != PA_CONTEXT_READY)
        if (!poll() || Clock::now() >= deadline)
            return;
    // Resolve the output's monitor explicitly. Never fall back to the default microphone.
    auto wait = [&](pa_operation* op) {
        std::unique_ptr<pa_operation, decltype(&pa_operation_unref)> query(op, pa_operation_unref);
        if (!query)
            return false;
        while (pa_operation_get_state(query.get()) == PA_OPERATION_RUNNING) {
            if (!poll() || Clock::now() >= deadline) {
                pa_operation_cancel(query.get());
                return false;
            }
        }
        return pa_operation_get_state(query.get()) == PA_OPERATION_DONE;
    };
    if (!wait(pa_context_get_server_info(
            ctx.get(),
            [](pa_context*, const pa_server_info* info, void* arg) {
                if (info && info->default_sink_name)
                    *static_cast<std::string*>(arg) = info->default_sink_name;
            },
            &sink)) ||
        sink.empty())
        return;
    if (!wait(pa_context_get_sink_info_by_name(
            ctx.get(), sink.c_str(),
            [](pa_context*, const pa_sink_info* info, int, void* arg) {
                if (info && info->monitor_source_name)
                    *static_cast<std::string*>(arg) = info->monitor_source_name;
            },
            &monitor)) ||
        monitor.empty())
        return;
    pa_sample_spec format{PA_SAMPLE_S16NE, sample_rate, static_cast<uint8_t>(channels)};
    pa_channel_map layout{};
    if (channels >= 6) {
        layout.channels = channels;
        const pa_channel_position_t positions[] = {
            PA_CHANNEL_POSITION_FRONT_LEFT, PA_CHANNEL_POSITION_FRONT_RIGHT, PA_CHANNEL_POSITION_FRONT_CENTER,
            PA_CHANNEL_POSITION_LFE, PA_CHANNEL_POSITION_REAR_LEFT, PA_CHANNEL_POSITION_REAR_RIGHT,
            PA_CHANNEL_POSITION_SIDE_LEFT, PA_CHANNEL_POSITION_SIDE_RIGHT};
        std::copy_n(positions, channels, layout.map);
    }
    auto release_stream = [](pa_stream* s) {
        pa_stream_disconnect(s);
        pa_stream_unref(s);
    };
    std::unique_ptr<pa_stream, decltype(release_stream)> stream(
        pa_stream_new(ctx.get(), "Desktop audio", &format, channels >= 6 ? &layout : nullptr), release_stream);
    const uint32_t block = audio_frame * channels * sizeof(int16_t);
    pa_buffer_attr attr{block * 6, UINT32_MAX, UINT32_MAX, UINT32_MAX, block};
    auto flags = static_cast<pa_stream_flags_t>(PA_STREAM_ADJUST_LATENCY | PA_STREAM_DONT_MOVE);
    if (!stream || pa_stream_connect_record(stream.get(), monitor.c_str(), &attr, flags) < 0)
        return;
    while (pa_stream_get_state(stream.get()) != PA_STREAM_READY) {
        if (!PA_STREAM_IS_GOOD(pa_stream_get_state(stream.get())) || !poll() || Clock::now() >= deadline)
            return;
    }
    std::array<int16_t, audio_frame * 8> silence{};
    while (poll() && pa_stream_get_state(stream.get()) == PA_STREAM_READY) {
        while (running) {
            const auto readable = pa_stream_readable_size(stream.get());
            if (readable == size_t(-1))
                return;
            if (!readable)
                break;
            const void* data = nullptr;
            size_t bytes = 0;
            if (pa_stream_peek(stream.get(), &data, &bytes) < 0)
                return;
            if (!bytes)
                break;
            size_t count = bytes / sizeof(int16_t);
            if (data)
                consume({static_cast<const int16_t*>(data), count});
            else
                while (count && running) {
                    auto n = std::min(count, silence.size());
                    consume({silence.data(), n});
                    count -= n;
                }
            if (pa_stream_drop(stream.get()) < 0)
                return;
        }
    }
}
} // namespace asl
