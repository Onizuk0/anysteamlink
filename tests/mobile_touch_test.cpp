#include "input/remote_input.hpp"
#include "protobuf/mobile_touch.pb-c.h"
#include "protobuf/remoteplay.pb-c.h"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string_view>
#include <vector>
#include <zlib.h>

using namespace asl;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #x); std::abort(); } } while (0)

namespace {
struct Recorder : InputSink {
    std::map<int, int> buttons, axes;
    bool stopped = false, enabled = false;
    void start(bool gamepad) override { enabled = gamepad; }
    void stop_gamepad() override { enabled = false; }
    void emit(Device d, uint16_t type, uint16_t code, int value) override {
        CHECK(d == Device::Pad);
        if (type == EV_KEY) buttons[code] = value;
        if (type == EV_ABS) axes[code] = value;
    }
    void stop() override { stopped = true; }
};

using Bytes = std::vector<uint8_t>;
Bytes pack(const ProtobufCMessage& msg) {
    Bytes out(protobuf_c_message_get_packed_size(&msg));
    protobuf_c_message_pack(&msg, out.data());
    return out;
}
Bytes envelope(const CHIDMessageFromRemote& msg) {
    auto data = pack(msg.base);
    CRemoteHIDMsg hid = CREMOTE_HIDMSG__INIT;
    hid.has_data = true;
    hid.data = {data.size(), data.data()};
    return pack(hid.base);
}
} // namespace

int main() {
    Recorder sink;
    uint32_t open = 0, app = 0, revision = 0;
    unsigned starts = 0, resyncs = 0, layouts = 0, announcements = 0;
    uint16_t pressed = 0;
    auto reply = [&](const CHIDMessageToRemote& msg) {
        switch (msg.command_case) {
        case CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_OPEN:
            CHECK(!open && std::string_view(msg.device_open->info->path) == "touch://0");
            CHECK(msg.device_open->info->product_id == 0x11fb);
            open = msg.request_id;
            break;
        case CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_START_INPUT_REPORTS:
            CHECK(msg.device_start_input_reports->device == 3 && msg.device_start_input_reports->length == 40);
            ++starts;
            break;
        case CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_REQUEST_FULL_REPORT:
            CHECK(msg.device_request_full_report->device == 3);
            ++resyncs;
            break;
        default: CHECK(false);
        }
    };
    auto control = [&](uint8_t type, const ProtobufCMessage& msg) {
        auto p = pack(msg);
        CHECK(p.size() < 1200);
        if (type == k_EStreamControlSetActivity) {
            auto* m = cset_activity_msg__unpack(nullptr, p.size(), p.data());
            CHECK(m && m->has_appid && m->appid && m->activity == k_EStreamActivityGame);
            app = m->appid;
            cset_activity_msg__free_unpacked(m, nullptr);
        } else if (type == k_EStreamControlTouchConfigActive) {
            auto* m = ctouch_config_active_msg__unpack(nullptr, p.size(), p.data());
            CHECK(m && m->appid == app && m->revision);
            revision = m->revision;
            ctouch_config_active_msg__free_unpacked(m, nullptr);
        } else if (type == k_EStreamControlTouchActionSetActive) {
            auto* m = ctouch_action_set_active_msg__unpack(nullptr, p.size(), p.data());
            CHECK(m && revision && m->appid == app && m->has_actionset_id && !m->actionset_id);
            ++announcements;
            ctouch_action_set_active_msg__free_unpacked(m, nullptr);
        } else {
            CHECK(type == k_EStreamControlSetTouchConfigData);
            auto* m = cset_touch_config_data_msg__unpack(nullptr, p.size(), p.data());
            CHECK(m && m->appid == app && m->revision == revision && m->has_data && m->has_layout);
            auto* cfg = asl_touch__config__unpack(nullptr, m->data.len, m->data.data);
            auto* layout = asl_touch__layouts__unpack(nullptr, m->layout.len, m->layout.data);
            CHECK(cfg && layout && layout->input_mode == 2 && cfg->n_actionsets == 1);
            auto* set = cfg->actionsets[0];
            CHECK(set->id == 0 && set->parent_id == -1 && set->n_controls == 18);
            std::set<std::pair<int, int>> controls;
            for (size_t i = 0; i < set->n_controls; ++i) {
                const auto* c = set->controls[i];
                CHECK(c->has_input_source && c->has_input_mode && c->has_input_element);
                controls.emplace(c->input_source, c->input_element);
            }
            CHECK(controls.size() == 18 && controls.contains({4, 12}) && controls.contains({12, 13}));
            asl_touch__config__free_unpacked(cfg, nullptr);
            asl_touch__layouts__free_unpacked(layout, nullptr);
            cset_touch_config_data_msg__free_unpacked(m, nullptr);
            ++layouts;
        }
    };

    CHIDDeviceInfo touch = CHIDDEVICE_INFO__INIT;
    char path[] = "touch://0";
    touch.path = path;
    touch.has_product_id = true;
    touch.product_id = 0x11fb;
    CHIDDeviceInfo* ptr = &touch;
    CHIDMessageFromRemote__UpdateDeviceList list = CHIDMESSAGE_FROM_REMOTE__UPDATE_DEVICE_LIST__INIT;
    list.devices = &ptr;
    list.n_devices = 1;
    CHIDMessageFromRemote msg = CHIDMESSAGE_FROM_REMOTE__INIT;
    msg.command_case = CHIDMESSAGE_FROM_REMOTE__COMMAND_UPDATE_DEVICE_LIST;
    msg.update_device_list = &list;
    auto devices = envelope(msg);
    CHECK(RemoteInput::is_device_list(devices));
    {
        Recorder disabled;
        RemoteInput input(disabled, reply, {}, control, false);
        input.handle(k_EStreamControlRemoteHID, devices, {}, 0, 0);
        CHECK(!disabled.enabled && !open && !app);
    }
    {
        RemoteInput input(sink, reply, [&](uint16_t bits) { pressed = bits; }, control);
        auto hid = [&](const auto& bytes) { input.handle(k_EStreamControlRemoteHID, bytes, {}, 0, 0); };
        CHECK(sink.enabled);
        input.touch = false; // Raw finger forwarding is independent of Mobile Touch HID.
        hid(devices);
        hid(devices);
        CHECK(open && app && announcements == 1 && !starts);
        CGetTouchConfigDataMsg req = CGET_TOUCH_CONFIG_DATA_MSG__INIT;
        req.has_appid = true;
        req.appid = app + 1;
        input.handle(k_EStreamControlGetTouchConfigData, pack(req.base), {}, 0, 0);
        CHECK(!layouts);
        req.appid = app;
        input.handle(k_EStreamControlGetTouchConfigData, pack(req.base), {}, 0, 0);
        CHECK(layouts == 1);

        CHIDMessageFromRemote__RequestResponse response = CHIDMESSAGE_FROM_REMOTE__REQUEST_RESPONSE__INIT;
        response.has_request_id = response.has_result = true;
        response.request_id = open;
        response.result = 3;
        msg.command_case = CHIDMESSAGE_FROM_REMOTE__COMMAND_RESPONSE;
        msg.response = &response;
        CHECK(!RemoteInput::is_device_list(envelope(msg)));
        hid(envelope(msg));
        CHECK(starts == 1);
        CHIDDeviceInputReport report = CHIDDEVICE_INPUT_REPORT__INIT;
        auto* one = &report;
        CHIDMessageFromRemote__DeviceInputReports__DeviceInputReport batch =
            CHIDMESSAGE_FROM_REMOTE__DEVICE_INPUT_REPORTS__DEVICE_INPUT_REPORT__INIT;
        batch.has_device = true;
        batch.device = 3;
        batch.n_reports = 1;
        batch.reports = &one;
        auto* group = &batch;
        CHIDMessageFromRemote__DeviceInputReports reports = CHIDMESSAGE_FROM_REMOTE__DEVICE_INPUT_REPORTS__INIT;
        reports.n_device_reports = 1;
        reports.device_reports = &group;
        msg.command_case = CHIDMESSAGE_FROM_REMOTE__COMMAND_REPORTS;
        msg.reports = &reports;
        std::array<uint8_t, 40> raw{};
        raw[0] = 0x82; // A + LT from a zero baseline
        uint8_t delta[] = {1, 0, 0, 0, 0, 0x82};
        report.has_delta_report = report.has_delta_report_crc = report.has_delta_report_size = true;
        report.delta_report = {sizeof delta, delta};
        report.delta_report_size = raw.size();
        report.delta_report_crc = crc32(0, raw.data(), raw.size());
        hid(envelope(msg));
        CHECK(pressed == 1 && sink.buttons[BTN_A] && sink.axes[ABS_Z] == 32767);
        report.delta_report_crc ^= 1;
        hid(envelope(msg));
        hid(envelope(msg));
        CHECK(resyncs == 1 && !sink.buttons[BTN_A] && !sink.axes[ABS_Z]);

        // Partial reports cannot re-arm a held button after losing sync.
        report.delta_report_crc ^= 1;
        hid(envelope(msg));
        CHECK(!sink.buttons[BTN_A]);
        Bytes mask(5, 0xff);
        mask.insert(mask.end(), raw.begin(), raw.end());
        report.delta_report = {mask.size(), mask.data()};
        hid(envelope(msg));
        CHECK(sink.buttons[BTN_A]);
        report = CHIDDEVICE_INPUT_REPORT__INIT;
        report.has_full_report = true;
        report.full_report = {raw.size() - 1, raw.data()};
        hid(envelope(msg));
        CHECK(!sink.buttons[BTN_A] && resyncs == 2);
        raw[0] = 0x7d; // B, X, Y, LB, RB, RT
        raw[1] = 0x79; // Up, down, Back, Guide, Start
        raw[2] = 0x40;
        raw[3] = 0x04;
        raw[9] = 0x80;
        raw[11] = 0x7f;
        raw[12] = 0x01;
        raw[14] = raw[15] = 0xff;
        report.full_report.len = raw.size();
        hid(envelope(msg));
        for (auto code : pad_buttons) CHECK(sink.buttons[code] == (code != BTN_A));
        CHECK(sink.axes[ABS_X] == -32768 && sink.axes[ABS_Y] == -32513);
        CHECK(sink.axes[ABS_RX] == 1 && sink.axes[ABS_RY] == 0 && sink.axes[ABS_RZ] == 32767);
        CHECK(!sink.axes[ABS_HAT0Y]);
        raw[1] = 0x06;
        hid(envelope(msg));
        CHECK(!sink.axes[ABS_HAT0X]);
        raw[1] = 0x05;
        hid(envelope(msg));
        CHECK(sink.axes[ABS_HAT0X] == -1 && sink.axes[ABS_HAT0Y] == -1);
        input.disable_gamepad();
        CHECK(!sink.enabled && !sink.stopped);
        hid(devices);
        hid(envelope(msg));
        CHECK(announcements == 1 && !sink.axes[ABS_HAT0X] && !sink.axes[ABS_HAT0Y]);
    }
    CHECK(sink.stopped);
    // Physical pad wins irrespective of list ordering. Return to Mobile Touch
    // when the physical controller is unplugged.
    CHIDDeviceInfo physical = CHIDDEVICE_INFO__INIT;
    char sdl[] = "sdl://1";
    physical.path = sdl;
    physical.has_is_generic_gamepad = physical.is_generic_gamepad = true;
    CHIDDeviceInfo* devices_both[] = {&touch, &physical};
    list.devices = devices_both;
    list.n_devices = 2;
    msg.command_case = CHIDMESSAGE_FROM_REMOTE__COMMAND_UPDATE_DEVICE_LIST;
    msg.update_device_list = &list;
    int opens = 0;
    RemotePad pad([&](const CHIDMessageToRemote& cmd) {
        CHECK(cmd.command_case == CHIDMESSAGE_TO_REMOTE__COMMAND_DEVICE_OPEN);
        CHECK(std::string_view(cmd.device_open->info->path) == (opens == 0 ? sdl : path));
        ++opens;
    }, [](GamepadState) {});
    pad.handle(msg);
    CHECK(!pad.mobile() && opens == 1);
    list.n_devices = 1;
    pad.handle(msg);
    CHECK(pad.mobile() && opens == 2);
    for (auto [code, value] : sink.buttons) CHECK(!value);
    for (auto [code, value] : sink.axes) CHECK(!value);
}
