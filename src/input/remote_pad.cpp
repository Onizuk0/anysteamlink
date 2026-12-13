#include "input/remote_pad.hpp"
#include "input/mobile_touch.hpp"
#include <algorithm>
#include <cstdio>
#include <string_view>
#include <zlib.h>

namespace asl {
void RemotePad::send(CHIDMessageToRemote& cmd) {
    if (++request_ == 0)
        ++request_;
    cmd.has_request_id = true;
    cmd.request_id = request_;
    reply_(cmd);
}

void RemotePad::write(std::span<uint8_t> bytes) {
    if (!device_ || mobile_) return;
    CHIDMessageToRemote__DeviceWrite op = CHIDMESSAGE_TO_REMOTE__DEVICE_WRITE__INIT;
    op.has_device = op.has_data = true;
    op.device = device_;
    op.data = {bytes.size(), bytes.data()};
    CHIDMessageToRemote command = CHIDMESSAGE_TO_REMOTE__INIT;
    command.command_case = CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_WRITE;
    command.device_write = &op;
    send(command);
}

void RemotePad::rumble(uint16_t low, uint16_t high, uint32_t duration_ms) {
    std::array<uint8_t, 21> report{1, uint8_t(low), uint8_t(low >> 8), uint8_t(high), uint8_t(high >> 8)};
    for (int i = 0; i < 4; ++i) report[5 + i] = uint8_t(duration_ms >> (8 * i));
    write(report);
}

void RemotePad::reset() {
    if (device_)
        apply_({});
    device_ = opening_ = 0;
    path_.clear();
    mobile_ = false;
    synced_ = requested_ = false;
    previous_.fill(0);
}

void RemotePad::open(CHIDMessageFromRemote__UpdateDeviceList& list) {
    CHIDDeviceInfo* candidate = nullptr;
    CHIDDeviceInfo* mobile = nullptr;
    for (size_t i = 0; i < list.n_devices; ++i) {
        auto* info = list.devices[i];
        if (!info->path || !*info->path || std::char_traits<char>::length(info->path) > 256)
            continue;
        if (std::string_view(info->path) == "touch://0" && info->vendor_id == 0 &&
            (!info->has_product_id || info->product_id == 0x11fb)) {
            mobile = info;
        } else if (info->is_generic_gamepad && (!candidate || path_ == info->path)) {
            candidate = info;
        }
    }
    // One output pad. Prefer a physical controller when both are present.
    if (!candidate) candidate = mobile;
    if (candidate && path_ == candidate->path && mobile_ == (candidate == mobile))
        return;
    if (device_) {
        CHIDMessageToRemote__DeviceClose close = CHIDMESSAGE_TO_REMOTE__DEVICE_CLOSE__INIT;
        close.has_device = true;
        close.device = device_;
        CHIDMessageToRemote cmd = CHIDMESSAGE_TO_REMOTE__INIT;
        cmd.command_case = CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_CLOSE;
        cmd.device_close = &close;
        send(cmd);
    }
    reset();
    if (!candidate)
        return;
    path_ = candidate->path;
    mobile_ = candidate == mobile;
    if (mobile_)
        std::printf("[ASL/Input] Opening Mobile Touch Control\n");
    CHIDMessageToRemote__DeviceOpen open = CHIDMESSAGE_TO_REMOTE__DEVICE_OPEN__INIT;
    CHIDDeviceInfo info = CHIDDEVICE_INFO__INIT;
    info.path = candidate->path;
    if (mobile_) {
        info.has_vendor_id = info.has_product_id = true;
        info.vendor_id = 0;
        info.product_id = 0x11fb;
        info.has_interface_number = true;
        info.interface_number = -1;
    }
    info.product_string = candidate->product_string;
    if (!info.product_string || std::char_traits<char>::length(info.product_string) > 128)
        info.product_string = info.path;
    open.info = &info;
    CHIDMessageToRemote cmd = CHIDMESSAGE_TO_REMOTE__INIT;
    cmd.command_case = CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_OPEN;
    cmd.device_open = &open;
    send(cmd);
    opening_ = cmd.request_id;
}

void RemotePad::accept(const CHIDMessageFromRemote__RequestResponse& response) {
    if (!opening_ || !response.has_request_id || response.request_id != opening_)
        return;
    opening_ = 0;
    if (!response.has_result || response.result <= 0) {
        if (mobile_) std::printf("[ASL/Input] Mobile Touch open failed (result=%d)\n", response.result);
        reset();
        return;
    }
    device_ = response.result;
    CHIDMessageToRemote__DeviceStartInputReports start = CHIDMESSAGE_TO_REMOTE__DEVICE_START_INPUT_REPORTS__INIT;
    start.has_device = start.has_length = true;
    start.device = device_;
    start.length = mobile_ ? mobile_touch::report_size : previous_.size();
    if (mobile_) std::printf("[ASL/Input] Mobile Touch opened, requesting %u-byte reports\n", start.length);
    CHIDMessageToRemote cmd = CHIDMESSAGE_TO_REMOTE__INIT;
    cmd.command_case = CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_START_INPUT_REPORTS;
    cmd.device_start_input_reports = &start;
    send(cmd);
    if (!mobile_) {
        std::array<uint8_t, 2> sensor{8, 1};
        write(sensor);
    }
}

void RemotePad::resync() {
    if (requested_)
        return;
    apply_({});
    synced_ = false;
    requested_ = true;
    if (mobile_) std::printf("[ASL/Input] Mobile Touch requesting full report\n");
    CHIDMessageToRemote__DeviceRequestFullReport request = CHIDMESSAGE_TO_REMOTE__DEVICE_REQUEST_FULL_REPORT__INIT;
    request.has_device = true;
    request.device = device_;
    CHIDMessageToRemote cmd = CHIDMESSAGE_TO_REMOTE__INIT;
    cmd.command_case = CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_REQUEST_FULL_REPORT;
    cmd.device_request_full_report = &request;
    send(cmd);
}

bool RemotePad::decode(const CHIDDeviceInputReport& item) {
    auto next = previous_;
    std::span<uint8_t> raw(next.data(), mobile_ ? mobile_touch::report_size : next.size());
    if (item.has_full_report && !item.has_delta_report) {
        if (item.full_report.len != raw.size())
            return false;
        std::copy_n(item.full_report.data, raw.size(), raw.begin());
    } else if (item.has_delta_report && !item.has_full_report) {
        // Mobile Touch can send a delta against a zero baseline first. After
        // a CRC error, only an explicit full report or a full mask is safe.
        const auto& d = item.delta_report;
        size_t cursor = raw.size() / 8;
        if (!item.has_delta_report_size || item.delta_report_size != raw.size() || !item.has_delta_report_crc ||
            d.len < cursor)
            return false;
        if (!synced_ && (!mobile_ || (requested_ &&
            !std::all_of(d.data, d.data + cursor, [](uint8_t mask) { return mask == 0xff; }))))
            return false;
        for (size_t i = 0; i < raw.size(); ++i) {
            if (!(d.data[i / 8] & (1u << (i % 8))))
                continue;
            if (cursor >= d.len)
                return false;
            raw[i] = d.data[cursor++];
        }
        if (cursor != d.len || crc32(0, raw.data(), raw.size()) != item.delta_report_crc)
            return false;
    } else
        return false;
    if (mobile_ && !synced_) std::printf("[ASL/Input] Mobile Touch reports synchronized\n");
    previous_ = next;
    synced_ = true;
    requested_ = false;
    if (mobile_) {
        apply_(mobile_touch::decode(raw.first<mobile_touch::report_size>()));
        return true;
    }
    GamepadState state;
    for (size_t i = 0; i < state.axes.size(); ++i)
        state.axes[i] = int16_t(raw[i * 2] | raw[i * 2 + 1] << 8);
    state.buttons = raw[16] | raw[17] << 8;
    if (raw[27] >= 3 && (raw[13] & 4)) {
        state.gyro_present = (raw[12] & 2) != 0;
        state.accel_present = (raw[12] & 4) != 0;
        for (int axis = 0; axis < 3; ++axis) {
            const int gyro = 28 + axis * 2;
            const int accel = 34 + axis * 2;
            state.gyro[axis] = int16_t(raw[gyro] | (uint16_t(raw[gyro + 1]) << 8));
            state.accel[axis] = int16_t(raw[accel] | (uint16_t(raw[accel + 1]) << 8));
        }
        uint32_t event_time = 0;
        for (int i = 0; i < 4; ++i) event_time |= uint32_t(raw[48 + i]) << (8 * i);
        state.sensor_time_us = event_time;
    }
    apply_(state);
    return true;
}

void RemotePad::handle(const CHIDMessageFromRemote& msg) {
    switch (msg.command_case) {
    case CHIDMESSAGE_FROM_REMOTE__COMMAND_UPDATE_DEVICE_LIST:
        open(*msg.update_device_list);
        break;
    case CHIDMESSAGE_FROM_REMOTE__COMMAND_RESPONSE:
        accept(*msg.response);
        break;
    case CHIDMESSAGE_FROM_REMOTE__COMMAND_REPORTS:
        if (!device_)
            return;
        for (size_t i = 0; i < msg.reports->n_device_reports; ++i) {
            auto& batch = *msg.reports->device_reports[i];
            if (!batch.has_device || batch.device != device_)
                continue;
            for (size_t j = 0; j < batch.n_reports; ++j)
                if (!decode(*batch.reports[j]))
                    resync();
        }
        break;
    case CHIDMESSAGE_FROM_REMOTE__COMMAND_CLOSE_DEVICE:
        if (msg.close_device->device == device_)
            reset();
        break;
    case CHIDMESSAGE_FROM_REMOTE__COMMAND_CLOSE_ALL_DEVICES:
        reset();
        break;
    default:
        break;
    }
}
} // namespace asl
