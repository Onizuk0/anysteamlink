#include "ui/system_tray.hpp"
#include <dbus/dbus.h>
#include <png.h>
#include <unistd.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <vector>

namespace asl {
namespace {

constexpr const char* kSniPath = "/StatusNotifierItem";
constexpr const char* kSniIface = "org.kde.StatusNotifierItem";
constexpr const char* kWatcherBus = "org.kde.StatusNotifierWatcher";
constexpr const char* kWatcherPath = "/StatusNotifierWatcher";
constexpr const char* kMenuPath = "/MenuBar";
constexpr const char* kMenuIface = "com.canonical.dbusmenu";
constexpr const char* kPropsIface = "org.freedesktop.DBus.Properties";
constexpr const char* kIntrospectIface = "org.freedesktop.DBus.Introspectable";

constexpr const char* kRootIntrospectXml =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
    "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <node name=\"StatusNotifierItem\"/>\n"
    "  <node name=\"MenuBar\"/>\n"
    "</node>\n";

constexpr const char* kSniIntrospectXml =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
    "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
    "    <method name=\"Introspect\"><arg name=\"data\" type=\"s\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Properties\">\n"
    "    <method name=\"Get\"><arg name=\"interface\" type=\"s\" direction=\"in\"/><arg name=\"property\" type=\"s\" direction=\"in\"/><arg name=\"value\" type=\"v\" direction=\"out\"/></method>\n"
    "    <method name=\"GetAll\"><arg name=\"interface\" type=\"s\" direction=\"in\"/><arg name=\"properties\" type=\"a{sv}\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "  <interface name=\"org.kde.StatusNotifierItem\">\n"
    "    <method name=\"ContextMenu\"><arg name=\"x\" type=\"i\" direction=\"in\"/><arg name=\"y\" type=\"i\" direction=\"in\"/></method>\n"
    "    <method name=\"Activate\"><arg name=\"x\" type=\"i\" direction=\"in\"/><arg name=\"y\" type=\"i\" direction=\"in\"/></method>\n"
    "    <method name=\"SecondaryActivate\"><arg name=\"x\" type=\"i\" direction=\"in\"/><arg name=\"y\" type=\"i\" direction=\"in\"/></method>\n"
    "    <method name=\"Scroll\"><arg name=\"delta\" type=\"i\" direction=\"in\"/><arg name=\"orientation\" type=\"s\" direction=\"in\"/></method>\n"
    "    <signal name=\"NewTitle\"/>\n"
    "    <signal name=\"NewIcon\"/>\n"
    "    <signal name=\"NewStatus\"><arg name=\"status\" type=\"s\"/></signal>\n"
    "    <signal name=\"NewToolTip\"/>\n"
    "    <property name=\"Category\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Id\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Title\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Status\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"WindowId\" type=\"u\" access=\"read\"/>\n"
    "    <property name=\"IconName\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"IconThemePath\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"IconPixmap\" type=\"a(iiay)\" access=\"read\"/>\n"
    "    <property name=\"OverlayIconName\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"OverlayIconPixmap\" type=\"a(iiay)\" access=\"read\"/>\n"
    "    <property name=\"AttentionIconName\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"AttentionIconPixmap\" type=\"a(iiay)\" access=\"read\"/>\n"
    "    <property name=\"AttentionMovieName\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"ToolTip\" type=\"(sa(iiay)ss)\" access=\"read\"/>\n"
    "    <property name=\"ItemIsMenu\" type=\"b\" access=\"read\"/>\n"
    "    <property name=\"Menu\" type=\"o\" access=\"read\"/>\n"
    "  </interface>\n"
    "</node>\n";

constexpr const char* kMenuIntrospectXml =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
    "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
    "    <method name=\"Introspect\"><arg name=\"data\" type=\"s\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Properties\">\n"
    "    <method name=\"Get\"><arg name=\"interface\" type=\"s\" direction=\"in\"/><arg name=\"property\" type=\"s\" direction=\"in\"/><arg name=\"value\" type=\"v\" direction=\"out\"/></method>\n"
    "    <method name=\"GetAll\"><arg name=\"interface\" type=\"s\" direction=\"in\"/><arg name=\"properties\" type=\"a{sv}\" direction=\"out\"/></method>\n"
    "  </interface>\n"
    "  <interface name=\"com.canonical.dbusmenu\">\n"
    "    <method name=\"GetLayout\">\n"
    "      <arg name=\"parentId\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"recursionDepth\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"propertyNames\" type=\"as\" direction=\"in\"/>\n"
    "      <arg name=\"revision\" type=\"u\" direction=\"out\"/>\n"
    "      <arg name=\"layout\" type=\"(ia{sv}av)\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"GetGroupProperties\">\n"
    "      <arg name=\"ids\" type=\"ai\" direction=\"in\"/>\n"
    "      <arg name=\"propertyNames\" type=\"as\" direction=\"in\"/>\n"
    "      <arg name=\"properties\" type=\"a(ia{sv})\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"GetProperty\">\n"
    "      <arg name=\"id\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"name\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"value\" type=\"v\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"Event\">\n"
    "      <arg name=\"id\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"eventId\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"data\" type=\"v\" direction=\"in\"/>\n"
    "      <arg name=\"timestamp\" type=\"u\" direction=\"in\"/>\n"
    "    </method>\n"
    "    <method name=\"EventGroup\">\n"
    "      <arg name=\"events\" type=\"a(isvu)\" direction=\"in\"/>\n"
    "      <arg name=\"idErrors\" type=\"ai\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"AboutToShow\">\n"
    "      <arg name=\"id\" type=\"i\" direction=\"in\"/>\n"
    "      <arg name=\"needUpdate\" type=\"b\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <method name=\"AboutToShowGroup\">\n"
    "      <arg name=\"ids\" type=\"ai\" direction=\"in\"/>\n"
    "      <arg name=\"updatesNeeded\" type=\"ai\" direction=\"out\"/>\n"
    "      <arg name=\"idErrors\" type=\"ai\" direction=\"out\"/>\n"
    "    </method>\n"
    "    <signal name=\"ItemsPropertiesUpdated\">\n"
    "      <arg name=\"updatedProps\" type=\"a(ia{sv})\"/>\n"
    "      <arg name=\"removedProps\" type=\"a(ias)\"/>\n"
    "    </signal>\n"
    "    <signal name=\"LayoutUpdated\">\n"
    "      <arg name=\"revision\" type=\"u\"/>\n"
    "      <arg name=\"parent\" type=\"i\"/>\n"
    "    </signal>\n"
    "    <property name=\"Version\" type=\"u\" access=\"read\"/>\n"
    "    <property name=\"TextDirection\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"Status\" type=\"s\" access=\"read\"/>\n"
    "    <property name=\"IconThemePath\" type=\"as\" access=\"read\"/>\n"
    "  </interface>\n"
    "</node>\n";

struct Pixmap {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> argb; // Network byte order (A, R, G, B) per SNI spec.
};

Pixmap downscale_argb(const std::vector<uint8_t>& rgba, int sw, int sh, int tw, int th) {
    Pixmap out{tw, th, std::vector<uint8_t>(static_cast<size_t>(tw) * th * 4u, 0)};
    for (int y = 0; y < th; ++y) {
        const int y0 = (y * sh) / th;
        const int y1 = std::max(y0 + 1, ((y + 1) * sh) / th);
        for (int x = 0; x < tw; ++x) {
            const int x0 = (x * sw) / tw;
            const int x1 = std::max(x0 + 1, ((x + 1) * sw) / tw);
            uint64_t a = 0, r = 0, g = 0, b = 0, count = 0;
            for (int sy = y0; sy < y1 && sy < sh; ++sy) {
                for (int sx = x0; sx < x1 && sx < sw; ++sx) {
                    const size_t idx = (static_cast<size_t>(sy) * sw + sx) * 4u;
                    const uint64_t sa = rgba[idx + 3];
                    r += rgba[idx + 0] * sa;
                    g += rgba[idx + 1] * sa;
                    b += rgba[idx + 2] * sa;
                    a += sa;
                    ++count;
                }
            }
            const size_t dst = (static_cast<size_t>(y) * tw + x) * 4u;
            if (count > 0 && a > 0) {
                out.argb[dst + 0] = static_cast<uint8_t>(a / count);
                out.argb[dst + 1] = static_cast<uint8_t>(std::min<uint64_t>(255, r / a));
                out.argb[dst + 2] = static_cast<uint8_t>(std::min<uint64_t>(255, g / a));
                out.argb[dst + 3] = static_cast<uint8_t>(std::min<uint64_t>(255, b / a));
            }
        }
    }
    return out;
}

std::vector<Pixmap> load_tray_pixmaps(const std::string& png_path) {
    if (png_path.empty()) return {};
    FILE* f = std::fopen(png_path.c_str(), "rb");
    if (!f) return {};
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    if (!png || !info || setjmp(png_jmpbuf(png))) {
        if (png) png_destroy_read_struct(&png, info ? &info : nullptr, nullptr);
        std::fclose(f);
        return {};
    }
    png_init_io(png, f);
    png_read_info(png, info);
    const int sw = static_cast<int>(png_get_image_width(png, info));
    const int sh = static_cast<int>(png_get_image_height(png, info));
    const int ct = png_get_color_type(png, info);
    const int bd = png_get_bit_depth(png, info);
    if (bd == 16) png_set_strip_16(png);
    if (ct == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (ct == PNG_COLOR_TYPE_GRAY && bd < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (ct == PNG_COLOR_TYPE_RGB || ct == PNG_COLOR_TYPE_GRAY || ct == PNG_COLOR_TYPE_PALETTE)
        png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    if (ct == PNG_COLOR_TYPE_GRAY || ct == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    png_read_update_info(png, info);

    std::vector<uint8_t> rgba(static_cast<size_t>(sw) * sh * 4u);
    std::vector<png_bytep> rows(static_cast<size_t>(sh));
    for (int y = 0; y < sh; ++y)
        rows[y] = rgba.data() + static_cast<size_t>(y) * sw * 4u;
    png_read_image(png, rows.data());
    png_destroy_read_struct(&png, &info, nullptr);
    std::fclose(f);

    if (sw <= 0 || sh <= 0) return {};
    return {downscale_argb(rgba, sw, sh, 32, 32), downscale_argb(rgba, sw, sh, 64, 64)};
}

void append_dict_string(DBusMessageIter* dict, const char* key, const char* val) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void append_dict_bool(DBusMessageIter* dict, const char* key, bool val) {
    DBusMessageIter entry, var;
    dbus_bool_t b = val ? TRUE : FALSE;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void append_dict_uint32(DBusMessageIter* dict, const char* key, uint32_t val) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void append_dict_object_path(DBusMessageIter* dict, const char* key, const char* path) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "o", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_OBJECT_PATH, &path);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

void append_pixmaps(DBusMessageIter* iter, const std::vector<Pixmap>& pixmaps) {
    DBusMessageIter arr;
    dbus_message_iter_open_container(iter, DBUS_TYPE_ARRAY, "(iiay)", &arr);
    for (const auto& pm : pixmaps) {
        DBusMessageIter st, bytes;
        dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, nullptr, &st);
        dbus_int32_t w = pm.width, h = pm.height;
        dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &w);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &h);
        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "y", &bytes);
        if (!pm.argb.empty()) {
            const uint8_t* ptr = pm.argb.data();
            dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &ptr, static_cast<int>(pm.argb.size()));
        }
        dbus_message_iter_close_container(&st, &bytes);
        dbus_message_iter_close_container(&arr, &st);
    }
    dbus_message_iter_close_container(iter, &arr);
}

void append_tooltip(DBusMessageIter* iter, const std::string& subtitle) {
    DBusMessageIter st, empty_pm;
    const char* empty = "";
    const char* title = "AnySteamLink";
    const char* sub = subtitle.c_str();
    dbus_message_iter_open_container(iter, DBUS_TYPE_STRUCT, nullptr, &st);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &empty);
    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "(iiay)", &empty_pm);
    dbus_message_iter_close_container(&st, &empty_pm);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &title);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &sub);
    dbus_message_iter_close_container(iter, &st);
}

} // namespace

struct SystemTray::Impl {
    DBusConnection* conn = nullptr;
    std::string bus_name;
    std::vector<Pixmap> pixmaps;
    TrayLabels labels{"AnySteamLink", "Open AnySteamLink", "Disconnect stream", "Quit"};
    bool streaming = false;
    bool watcher_present = false;
    uint32_t menu_revision = 1;
    std::deque<TrayAction> actions;

    void register_with_watcher() {
        if (!conn) return;
        DBusError err;
        dbus_error_init(&err);
        watcher_present = dbus_bus_name_has_owner(conn, kWatcherBus, &err) != FALSE;
        if (dbus_error_is_set(&err)) {
            dbus_error_free(&err);
            watcher_present = false;
        }
        if (!watcher_present) return;

        DBusMessage* msg = dbus_message_new_method_call(kWatcherBus, kWatcherPath, kWatcherBus,
                                                        "RegisterStatusNotifierItem");
        if (!msg) return;
        const char* name = bus_name.c_str();
        dbus_message_append_args(msg, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
        dbus_connection_send(conn, msg, nullptr);
        dbus_message_unref(msg);
        dbus_connection_flush(conn);
    }

    void append_sni_property_value(DBusMessageIter* var_parent, const char* prop) const {
        DBusMessageIter var;
        auto put_s = [&](const char* val) {
            dbus_message_iter_open_container(var_parent, DBUS_TYPE_VARIANT, "s", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
            dbus_message_iter_close_container(var_parent, &var);
        };
        if (std::strcmp(prop, "Category") == 0) put_s("ApplicationStatus");
        else if (std::strcmp(prop, "Id") == 0) put_s("anysteamlink");
        else if (std::strcmp(prop, "Title") == 0) put_s("AnySteamLink");
        else if (std::strcmp(prop, "Status") == 0) put_s("Active");
        else if (std::strcmp(prop, "WindowId") == 0) {
            dbus_uint32_t zero = 0;
            dbus_message_iter_open_container(var_parent, DBUS_TYPE_VARIANT, "u", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &zero);
            dbus_message_iter_close_container(var_parent, &var);
        } else if (std::strcmp(prop, "ItemIsMenu") == 0) {
            dbus_bool_t f = FALSE;
            dbus_message_iter_open_container(var_parent, DBUS_TYPE_VARIANT, "b", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &f);
            dbus_message_iter_close_container(var_parent, &var);
        } else if (std::strcmp(prop, "Menu") == 0) {
            const char* p = kMenuPath;
            dbus_message_iter_open_container(var_parent, DBUS_TYPE_VARIANT, "o", &var);
            dbus_message_iter_append_basic(&var, DBUS_TYPE_OBJECT_PATH, &p);
            dbus_message_iter_close_container(var_parent, &var);
        } else if (std::strcmp(prop, "IconName") == 0) {
            put_s(pixmaps.empty() ? "anysteamlink" : "");
        } else if (std::strcmp(prop, "IconThemePath") == 0 ||
                   std::strcmp(prop, "OverlayIconName") == 0 ||
                   std::strcmp(prop, "AttentionIconName") == 0 ||
                   std::strcmp(prop, "AttentionMovieName") == 0) {
            put_s("");
        } else if (std::strcmp(prop, "IconPixmap") == 0) {
            dbus_message_iter_open_container(var_parent, DBUS_TYPE_VARIANT, "a(iiay)", &var);
            append_pixmaps(&var, pixmaps);
            dbus_message_iter_close_container(var_parent, &var);
        } else if (std::strcmp(prop, "OverlayIconPixmap") == 0 ||
                   std::strcmp(prop, "AttentionIconPixmap") == 0) {
            static const std::vector<Pixmap> empty;
            dbus_message_iter_open_container(var_parent, DBUS_TYPE_VARIANT, "a(iiay)", &var);
            append_pixmaps(&var, empty);
            dbus_message_iter_close_container(var_parent, &var);
        } else if (std::strcmp(prop, "ToolTip") == 0) {
            dbus_message_iter_open_container(var_parent, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &var);
            append_tooltip(&var, labels.tooltip);
            dbus_message_iter_close_container(var_parent, &var);
        }
    }

    void append_menu_item_props(DBusMessageIter* dict, int32_t id) const {
        if (id == 0) {
            append_dict_string(dict, "children-display", "submenu");
        } else if (id == 1) {
            append_dict_string(dict, "label", labels.open.c_str());
            append_dict_bool(dict, "enabled", true);
            append_dict_bool(dict, "visible", true);
        } else if (id == 2) {
            append_dict_string(dict, "label", labels.disconnect.c_str());
            append_dict_bool(dict, "enabled", streaming);
            append_dict_bool(dict, "visible", true);
        } else if (id == 3) {
            append_dict_string(dict, "type", "separator");
            append_dict_bool(dict, "visible", true);
        } else if (id == 4) {
            append_dict_string(dict, "label", labels.quit.c_str());
            append_dict_bool(dict, "enabled", true);
            append_dict_bool(dict, "visible", true);
        }
    }

    void append_menu_node(DBusMessageIter* parent, int32_t id, int32_t depth) const {
        DBusMessageIter st, props, children;
        dbus_message_iter_open_container(parent, DBUS_TYPE_STRUCT, nullptr, &st);
        dbus_int32_t item_id = id;
        dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &item_id);
        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &props);
        append_menu_item_props(&props, id);
        dbus_message_iter_close_container(&st, &props);
        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "v", &children);
        if (id == 0 && (depth != 0)) {
            const int32_t child_depth = depth > 0 ? depth - 1 : -1;
            for (int32_t cid : {1, 2, 3, 4}) {
                DBusMessageIter var;
                dbus_message_iter_open_container(&children, DBUS_TYPE_VARIANT, "(ia{sv}av)", &var);
                append_menu_node(&var, cid, child_depth);
                dbus_message_iter_close_container(&children, &var);
            }
        }
        dbus_message_iter_close_container(&st, &children);
        dbus_message_iter_close_container(parent, &st);
    }

    void handle_menu_event(int32_t id, const char* event_id) {
        if (!event_id || std::strcmp(event_id, "clicked") != 0) return;
        if (id == 1) actions.push_back(TrayAction::Open);
        else if (id == 2 && streaming) actions.push_back(TrayAction::Disconnect);
        else if (id == 4) actions.push_back(TrayAction::Quit);
    }

    static DBusHandlerResult on_root_msg(DBusConnection* c, DBusMessage* msg, void*) {
        if (dbus_message_is_method_call(msg, kIntrospectIface, "Introspect")) {
            DBusMessage* rep = dbus_message_new_method_return(msg);
            if (rep) {
                const char* xml = kRootIntrospectXml;
                dbus_message_append_args(rep, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    static DBusHandlerResult on_sni_msg(DBusConnection* c, DBusMessage* msg, void* data) {
        auto* self = static_cast<Impl*>(data);
        if (dbus_message_is_method_call(msg, kIntrospectIface, "Introspect")) {
            DBusMessage* rep = dbus_message_new_method_return(msg);
            if (rep) {
                const char* xml = kSniIntrospectXml;
                dbus_message_append_args(rep, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kPropsIface, "Get")) {
            const char* iface = nullptr;
            const char* prop = nullptr;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &iface,
                                      DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID) && prop) {
                DBusMessage* rep = dbus_message_new_method_return(msg);
                if (rep) {
                    DBusMessageIter it;
                    dbus_message_iter_init_append(rep, &it);
                    self->append_sni_property_value(&it, prop);
                    dbus_connection_send(c, rep, nullptr);
                    dbus_message_unref(rep);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            }
        }
        if (dbus_message_is_method_call(msg, kPropsIface, "GetAll")) {
            DBusMessage* rep = dbus_message_new_method_return(msg);
            if (rep) {
                DBusMessageIter it, dict;
                dbus_message_iter_init_append(rep, &it);
                dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
                append_dict_string(&dict, "Category", "ApplicationStatus");
                append_dict_string(&dict, "Id", "anysteamlink");
                append_dict_string(&dict, "Title", "AnySteamLink");
                append_dict_string(&dict, "Status", "Active");
                append_dict_uint32(&dict, "WindowId", 0);
                append_dict_bool(&dict, "ItemIsMenu", false);
                append_dict_object_path(&dict, "Menu", kMenuPath);
                append_dict_string(&dict, "IconName", self->pixmaps.empty() ? "anysteamlink" : "");
                append_dict_string(&dict, "IconThemePath", "");
                append_dict_string(&dict, "OverlayIconName", "");
                append_dict_string(&dict, "AttentionIconName", "");
                append_dict_string(&dict, "AttentionMovieName", "");
                {
                    DBusMessageIter entry, var;
                    const char* k = "IconPixmap";
                    dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
                    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k);
                    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a(iiay)", &var);
                    append_pixmaps(&var, self->pixmaps);
                    dbus_message_iter_close_container(&entry, &var);
                    dbus_message_iter_close_container(&dict, &entry);
                }
                {
                    static const std::vector<Pixmap> empty;
                    for (const char* k : {"OverlayIconPixmap", "AttentionIconPixmap"}) {
                        DBusMessageIter entry, var;
                        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
                        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k);
                        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "a(iiay)", &var);
                        append_pixmaps(&var, empty);
                        dbus_message_iter_close_container(&entry, &var);
                        dbus_message_iter_close_container(&dict, &entry);
                    }
                }
                {
                    DBusMessageIter entry, var;
                    const char* k = "ToolTip";
                    dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
                    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k);
                    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &var);
                    append_tooltip(&var, self->labels.tooltip);
                    dbus_message_iter_close_container(&entry, &var);
                    dbus_message_iter_close_container(&dict, &entry);
                }
                dbus_message_iter_close_container(&it, &dict);
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kSniIface, "Activate") ||
            dbus_message_is_method_call(msg, kSniIface, "SecondaryActivate")) {
            self->actions.push_back(TrayAction::Open);
            if (DBusMessage* rep = dbus_message_new_method_return(msg)) {
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kSniIface, "ContextMenu") ||
            dbus_message_is_method_call(msg, kSniIface, "Scroll")) {
            if (DBusMessage* rep = dbus_message_new_method_return(msg)) {
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    static DBusHandlerResult on_menu_msg(DBusConnection* c, DBusMessage* msg, void* data) {
        auto* self = static_cast<Impl*>(data);
        if (dbus_message_is_method_call(msg, kIntrospectIface, "Introspect")) {
            DBusMessage* rep = dbus_message_new_method_return(msg);
            if (rep) {
                const char* xml = kMenuIntrospectXml;
                dbus_message_append_args(rep, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kPropsIface, "Get")) {
            const char* iface = nullptr;
            const char* prop = nullptr;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &iface,
                                      DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID) && prop) {
                DBusMessage* rep = dbus_message_new_method_return(msg);
                if (rep) {
                    DBusMessageIter it, var;
                    dbus_message_iter_init_append(rep, &it);
                    if (std::strcmp(prop, "Version") == 0) {
                        dbus_uint32_t v = 3;
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "u", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &v);
                        dbus_message_iter_close_container(&it, &var);
                    } else if (std::strcmp(prop, "TextDirection") == 0) {
                        const char* v = "ltr";
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &v);
                        dbus_message_iter_close_container(&it, &var);
                    } else if (std::strcmp(prop, "Status") == 0) {
                        const char* v = "normal";
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &v);
                        dbus_message_iter_close_container(&it, &var);
                    } else {
                        DBusMessageIter arr;
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "as", &var);
                        dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr);
                        dbus_message_iter_close_container(&var, &arr);
                        dbus_message_iter_close_container(&it, &var);
                    }
                    dbus_connection_send(c, rep, nullptr);
                    dbus_message_unref(rep);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            }
        }
        if (dbus_message_is_method_call(msg, kPropsIface, "GetAll")) {
            DBusMessage* rep = dbus_message_new_method_return(msg);
            if (rep) {
                DBusMessageIter it, dict, entry, var, arr;
                dbus_message_iter_init_append(rep, &it);
                dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
                append_dict_uint32(&dict, "Version", 3);
                append_dict_string(&dict, "TextDirection", "ltr");
                append_dict_string(&dict, "Status", "normal");
                const char* k = "IconThemePath";
                dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
                dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k);
                dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "as", &var);
                dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr);
                dbus_message_iter_close_container(&var, &arr);
                dbus_message_iter_close_container(&entry, &var);
                dbus_message_iter_close_container(&dict, &entry);
                dbus_message_iter_close_container(&it, &dict);
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kMenuIface, "GetLayout")) {
            dbus_int32_t parent_id = 0, depth = -1;
            DBusMessageIter args;
            if (dbus_message_iter_init(msg, &args)) {
                if (dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT32) {
                    dbus_message_iter_get_basic(&args, &parent_id);
                    dbus_message_iter_next(&args);
                }
                if (dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT32)
                    dbus_message_iter_get_basic(&args, &depth);
            }
            DBusMessage* rep = dbus_message_new_method_return(msg);
            if (rep) {
                DBusMessageIter it;
                dbus_message_iter_init_append(rep, &it);
                dbus_uint32_t rev = self->menu_revision;
                dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &rev);
                self->append_menu_node(&it, parent_id, depth);
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kMenuIface, "GetGroupProperties")) {
            std::vector<int32_t> ids;
            DBusMessageIter args, arr;
            if (dbus_message_iter_init(msg, &args) && dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_ARRAY) {
                dbus_message_iter_recurse(&args, &arr);
                while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_INT32) {
                    dbus_int32_t id = 0;
                    dbus_message_iter_get_basic(&arr, &id);
                    ids.push_back(id);
                    dbus_message_iter_next(&arr);
                }
            }
            if (ids.empty()) ids = {0, 1, 2, 3, 4};
            DBusMessage* rep = dbus_message_new_method_return(msg);
            if (rep) {
                DBusMessageIter it, out_arr;
                dbus_message_iter_init_append(rep, &it);
                dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "(ia{sv})", &out_arr);
                for (int32_t id : ids) {
                    DBusMessageIter st, dict;
                    dbus_message_iter_open_container(&out_arr, DBUS_TYPE_STRUCT, nullptr, &st);
                    dbus_int32_t item_id = id;
                    dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &item_id);
                    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &dict);
                    self->append_menu_item_props(&dict, id);
                    dbus_message_iter_close_container(&st, &dict);
                    dbus_message_iter_close_container(&out_arr, &st);
                }
                dbus_message_iter_close_container(&it, &out_arr);
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kMenuIface, "GetProperty")) {
            dbus_int32_t id = 0;
            const char* name = nullptr;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_INT32, &id, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID) && name) {
                DBusMessage* rep = dbus_message_new_method_return(msg);
                if (rep) {
                    DBusMessageIter it, var;
                    dbus_message_iter_init_append(rep, &it);
                    if (std::strcmp(name, "label") == 0) {
                        const char* v = (id == 1) ? self->labels.open.c_str()
                                      : (id == 2) ? self->labels.disconnect.c_str()
                                      : (id == 4) ? self->labels.quit.c_str() : "";
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &v);
                        dbus_message_iter_close_container(&it, &var);
                    } else if (std::strcmp(name, "enabled") == 0) {
                        dbus_bool_t v = (id == 2) ? (self->streaming ? TRUE : FALSE) : TRUE;
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &v);
                        dbus_message_iter_close_container(&it, &var);
                    } else if (std::strcmp(name, "visible") == 0) {
                        dbus_bool_t v = TRUE;
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &v);
                        dbus_message_iter_close_container(&it, &var);
                    } else if (std::strcmp(name, "type") == 0) {
                        const char* v = (id == 3) ? "separator" : "standard";
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &v);
                        dbus_message_iter_close_container(&it, &var);
                    } else {
                        const char* v = "";
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &v);
                        dbus_message_iter_close_container(&it, &var);
                    }
                    dbus_connection_send(c, rep, nullptr);
                    dbus_message_unref(rep);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            }
        }
        if (dbus_message_is_method_call(msg, kMenuIface, "Event")) {
            DBusMessageIter args;
            if (dbus_message_iter_init(msg, &args)) {
                dbus_int32_t id = 0;
                const char* ev = nullptr;
                if (dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_INT32) {
                    dbus_message_iter_get_basic(&args, &id);
                    dbus_message_iter_next(&args);
                }
                if (dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_STRING)
                    dbus_message_iter_get_basic(&args, &ev);
                self->handle_menu_event(id, ev);
            }
            if (DBusMessage* rep = dbus_message_new_method_return(msg)) {
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kMenuIface, "EventGroup")) {
            DBusMessageIter args, arr;
            if (dbus_message_iter_init(msg, &args) && dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_ARRAY) {
                dbus_message_iter_recurse(&args, &arr);
                while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_STRUCT) {
                    DBusMessageIter st;
                    dbus_message_iter_recurse(&arr, &st);
                    dbus_int32_t id = 0;
                    const char* ev = nullptr;
                    if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_INT32) {
                        dbus_message_iter_get_basic(&st, &id);
                        dbus_message_iter_next(&st);
                    }
                    if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_STRING)
                        dbus_message_iter_get_basic(&st, &ev);
                    self->handle_menu_event(id, ev);
                    dbus_message_iter_next(&arr);
                }
            }
            if (DBusMessage* rep = dbus_message_new_method_return(msg)) {
                DBusMessageIter it, errs;
                dbus_message_iter_init_append(rep, &it);
                dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "i", &errs);
                dbus_message_iter_close_container(&it, &errs);
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kMenuIface, "AboutToShow")) {
            if (DBusMessage* rep = dbus_message_new_method_return(msg)) {
                dbus_bool_t upd = FALSE;
                dbus_message_append_args(rep, DBUS_TYPE_BOOLEAN, &upd, DBUS_TYPE_INVALID);
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, kMenuIface, "AboutToShowGroup")) {
            if (DBusMessage* rep = dbus_message_new_method_return(msg)) {
                DBusMessageIter it, a1, a2;
                dbus_message_iter_init_append(rep, &it);
                dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "i", &a1);
                dbus_message_iter_close_container(&it, &a1);
                dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "i", &a2);
                dbus_message_iter_close_container(&it, &a2);
                dbus_connection_send(c, rep, nullptr);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    static DBusHandlerResult on_filter(DBusConnection*, DBusMessage* msg, void* data) {
        auto* self = static_cast<Impl*>(data);
        if (dbus_message_is_signal(msg, "org.freedesktop.DBus", "NameOwnerChanged")) {
            const char* name = nullptr;
            const char* old_owner = nullptr;
            const char* new_owner = nullptr;
            if (dbus_message_get_args(msg, nullptr, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &old_owner,
                                      DBUS_TYPE_STRING, &new_owner, DBUS_TYPE_INVALID) &&
                name && std::strcmp(name, kWatcherBus) == 0) {
                self->watcher_present = (new_owner && *new_owner);
                if (self->watcher_present) self->register_with_watcher();
            }
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
};

SystemTray::SystemTray() = default;
SystemTray::~SystemTray() { shutdown(); }

bool SystemTray::init(const std::string& icon_png_path) {
    shutdown();
    DBusError err;
    dbus_error_init(&err);
    DBusConnection* conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!conn || dbus_error_is_set(&err)) {
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
        if (conn) {
            dbus_connection_close(conn);
            dbus_connection_unref(conn);
        }
        return false;
    }
    dbus_connection_set_exit_on_disconnect(conn, FALSE);

    auto impl = std::make_unique<Impl>();
    impl->conn = conn;
    impl->pixmaps = load_tray_pixmaps(icon_png_path);
    impl->bus_name = "org.kde.StatusNotifierItem-" + std::to_string(getpid()) + "-1";

    dbus_bus_request_name(conn, impl->bus_name.c_str(), DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
    if (dbus_error_is_set(&err)) dbus_error_free(&err);

    static const DBusObjectPathVTable root_vt{nullptr, Impl::on_root_msg, nullptr, nullptr, nullptr, nullptr};
    static const DBusObjectPathVTable sni_vt{nullptr, Impl::on_sni_msg, nullptr, nullptr, nullptr, nullptr};
    static const DBusObjectPathVTable menu_vt{nullptr, Impl::on_menu_msg, nullptr, nullptr, nullptr, nullptr};
    dbus_connection_register_object_path(conn, "/", &root_vt, impl.get());
    dbus_connection_register_object_path(conn, kSniPath, &sni_vt, impl.get());
    dbus_connection_register_object_path(conn, kMenuPath, &menu_vt, impl.get());
    dbus_connection_add_filter(conn, Impl::on_filter, impl.get(), nullptr);

    dbus_bus_add_match(conn,
        "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
        "member='NameOwnerChanged',arg0='org.kde.StatusNotifierWatcher'", &err);
    if (dbus_error_is_set(&err)) dbus_error_free(&err);

    impl->register_with_watcher();
    impl_ = std::move(impl);
    return true;
}

void SystemTray::shutdown() {
    if (!impl_) return;
    if (impl_->conn) {
        dbus_connection_remove_filter(impl_->conn, Impl::on_filter, impl_.get());
        dbus_connection_unregister_object_path(impl_->conn, kMenuPath);
        dbus_connection_unregister_object_path(impl_->conn, kSniPath);
        dbus_connection_unregister_object_path(impl_->conn, "/");
        dbus_connection_close(impl_->conn);
        dbus_connection_unref(impl_->conn);
        impl_->conn = nullptr;
    }
    impl_.reset();
}

bool SystemTray::available() const {
    return impl_ && impl_->conn && impl_->watcher_present;
}

void SystemTray::update(const TrayLabels& labels, bool streaming) {
    if (!impl_ || !impl_->conn) return;
    if (impl_->labels == labels && impl_->streaming == streaming) return;
    impl_->labels = labels;
    impl_->streaming = streaming;
    ++impl_->menu_revision;

    if (DBusMessage* sig = dbus_message_new_signal(kMenuPath, kMenuIface, "LayoutUpdated")) {
        dbus_uint32_t rev = impl_->menu_revision;
        dbus_int32_t parent = 0;
        dbus_message_append_args(sig, DBUS_TYPE_UINT32, &rev, DBUS_TYPE_INT32, &parent, DBUS_TYPE_INVALID);
        dbus_connection_send(impl_->conn, sig, nullptr);
        dbus_message_unref(sig);
    }
    if (DBusMessage* sig = dbus_message_new_signal(kSniPath, kSniIface, "NewToolTip")) {
        dbus_connection_send(impl_->conn, sig, nullptr);
        dbus_message_unref(sig);
    }
    dbus_connection_flush(impl_->conn);
}

TrayAction SystemTray::poll() {
    if (!impl_ || !impl_->conn) return TrayAction::None;
    dbus_connection_read_write(impl_->conn, 0);
    while (dbus_connection_dispatch(impl_->conn) == DBUS_DISPATCH_DATA_REMAINS) {}
    if (impl_->actions.empty()) return TrayAction::None;
    const TrayAction act = impl_->actions.front();
    impl_->actions.pop_front();
    return act;
}

} // namespace asl
