#include "audio/remote_microphone.hpp"
#ifdef _WIN32
#include <SDL2/SDL.h>
#else
#include <pulse/pulseaudio.h>
#endif
#include <chrono>
#include <cstdio>
#include <memory>

namespace asl {
bool RemoteMicrophone::start(std::string sink, const CStartAudioDataMsg& format) {
    if (sink.empty() || format.channel < 3 || format.channel > 31 || !format.has_codec ||
        format.codec != k_EStreamAudioCodecOpus || format.frequency != sample_rate ||
        (format.channels != 1 && format.channels != 2))
        return false;
    stop();
    channel_ = format.channel;
    running_ = true;
    worker_ = std::thread(&RemoteMicrophone::play, this, std::move(sink), format.channels);
    return true;
}

void RemoteMicrophone::stop() {
    running_ = false;
    if (worker_.joinable()) worker_.join();
    packets_.clear();
    last_frame_.reset();
    channel_ = 0;
}

void RemoteMicrophone::receive(uint8_t channel, std::span<const uint8_t> frame) {
    if (!running_ || channel != channel_ || frame.size() <= 13 || frame.size() > 13 + 1275 ||
        frame[0] != k_EStreamDataPacket)
        return;
    const uint16_t id = frame[1] | (uint16_t(frame[2]) << 8);
    if (last_frame_ && (id == *last_frame_ || uint16_t(id - *last_frame_) >= 0x8000))
        return;
    last_frame_ = id;
    std::lock_guard lock(mutex_);
    if (packets_.size() >= 8) packets_.pop_front();
    packets_.emplace_back(frame.begin() + 13, frame.end());
}

void RemoteMicrophone::play(std::string sink, int channels) {
#ifdef _WIN32
    SDL_AudioSpec format{};
    format.freq=sample_rate;
    format.channels=channels;
    format.format=AUDIO_S16SYS;
    format.samples=audio_frame;
    auto device=SDL_OpenAudioDevice(sink=="default"?nullptr:sink.c_str(),0,&format,nullptr,0);
    if (!device) return;
    int error=0;
    std::unique_ptr<OpusDecoder,decltype(&opus_decoder_destroy)> decoder(
        opus_decoder_create(sample_rate,channels,&error),opus_decoder_destroy);
    SDL_PauseAudioDevice(device,0);
    std::array<int16_t,5760*2> pcm{};
    while (decoder && running_) {
        std::vector<uint8_t> packet;
        {
            std::lock_guard lock(mutex_);
            if (!packets_.empty()) {
                packet=std::move(packets_.front());
                packets_.pop_front();
            }
        }
        if (packet.empty()) {SDL_Delay(2);continue;}
        const int count=opus_decode(decoder.get(),packet.data(),packet.size(),pcm.data(),5760,0);
        if (count>0 && SDL_GetQueuedAudioSize(device)<audio_frame*channels*16u)
            SDL_QueueAudio(device,pcm.data(),count*channels*sizeof(int16_t));
    }
    SDL_CloseAudioDevice(device);
#else
    using namespace std::chrono_literals;
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + 3s;
    auto run = [&]() {
        std::unique_ptr<pa_mainloop, decltype(&pa_mainloop_free)> loop(pa_mainloop_new(), pa_mainloop_free);
        if (!loop) return;
        auto close_context = [](pa_context* c) { pa_context_disconnect(c); pa_context_unref(c); };
        std::unique_ptr<pa_context, decltype(close_context)> context(
            pa_context_new(pa_mainloop_get_api(loop.get()), "AnySteamLink microphone"), close_context);
        if (!context || pa_context_connect(context.get(), nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0) return;
        auto poll = [&]() {
            if (!running_ || pa_mainloop_iterate(loop.get(), 0, nullptr) < 0 ||
                !PA_CONTEXT_IS_GOOD(pa_context_get_state(context.get())))
                return false;
            std::this_thread::sleep_for(2ms);
            return true;
        };
        while (pa_context_get_state(context.get()) != PA_CONTEXT_READY)
            if (!poll() || Clock::now() >= deadline) return;

        const pa_sample_spec samples{PA_SAMPLE_S16NE, sample_rate, static_cast<uint8_t>(channels)};
        auto close_stream = [](pa_stream* s) { pa_stream_disconnect(s); pa_stream_unref(s); };
        std::unique_ptr<pa_stream, decltype(close_stream)> stream(
            pa_stream_new(context.get(), "Remote microphone", &samples, nullptr), close_stream);
        const uint32_t block = audio_frame * channels * sizeof(int16_t);
        const pa_buffer_attr attr{block * 12, block * 4, 0, block, UINT32_MAX};
        const auto flags = static_cast<pa_stream_flags_t>(PA_STREAM_ADJUST_LATENCY | PA_STREAM_DONT_MOVE);
        if (!stream || pa_stream_connect_playback(stream.get(), sink.c_str(), &attr, flags, nullptr, nullptr) < 0)
            return;
        while (pa_stream_get_state(stream.get()) != PA_STREAM_READY)
            if (!PA_STREAM_IS_GOOD(pa_stream_get_state(stream.get())) || !poll() || Clock::now() >= deadline)
                return;

        int error = 0;
        std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> decoder(
            opus_decoder_create(sample_rate, channels, &error), opus_decoder_destroy);
        if (!decoder) return;
        std::array<int16_t, 5760 * 2> pcm{};
        std::printf("[ASL/Mic] Opus %d channel(s) connected to %s\n", channels, sink.c_str());
        std::vector<uint8_t> packet;
        while (poll() && pa_stream_get_state(stream.get()) == PA_STREAM_READY) {
            {
                std::lock_guard lock(mutex_);
                if (packets_.empty()) continue;
                packet = std::move(packets_.front());
                packets_.pop_front();
            }
            const int frames = opus_decode(decoder.get(), packet.data(), packet.size(), pcm.data(), 5760, 0);
            if (frames <= 0) continue;
            const size_t bytes = frames * channels * sizeof(int16_t);
            const size_t writable = pa_stream_writable_size(stream.get());
            if (writable == size_t(-1)) return;
            if (bytes <= writable && pa_stream_write(stream.get(), pcm.data(), bytes, nullptr, 0, PA_SEEK_RELATIVE) < 0)
                return;
        }
    };
    run();
#endif
    if (running_.exchange(false))
        std::fprintf(stderr, "[ASL/Mic] Playback sink %s unavailable\n", sink.c_str());
}
}
