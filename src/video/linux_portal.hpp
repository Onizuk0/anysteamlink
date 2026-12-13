#pragma once
#include <dbus/dbus.h>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unistd.h>

namespace asl::portal {

struct ScreenCastResult {
    bool ok = false;
    bool cancelled = false;
    int pw_fd = -1;
    uint32_t node_id = 0;
    std::string restore_token;
};

inline void append_dict_str(DBusMessageIter* dict, const char* key, const char* val) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

inline void append_dict_u32(DBusMessageIter* dict, const char* key, uint32_t val) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

inline void append_dict_bool(DBusMessageIter* dict, const char* key, dbus_bool_t val) {
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

inline DBusMessage* wait_portal_response(DBusConnection* conn, const std::string& req_path, uint32_t& out_code) {
    out_code = 2;
    for (int tries = 0; tries < 600; ++tries) { // до 60 сек на клик пользователя в диалоге
        dbus_connection_read_write(conn, 100);
        while (DBusMessage* msg = dbus_connection_pop_message(conn)) {
            if (dbus_message_is_signal(msg, "org.freedesktop.portal.Request", "Response") &&
                dbus_message_get_path(msg) && req_path == dbus_message_get_path(msg)) {
                DBusMessageIter it;
                if (dbus_message_iter_init(msg, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_UINT32) {
                    dbus_message_iter_get_basic(&it, &out_code);
                    return msg;
                }
            }
            dbus_message_unref(msg);
        }
    }
    return nullptr;
}

inline ScreenCastResult open_screencast(const std::string& prev_token) {
    ScreenCastResult res{};
    DBusError err; dbus_error_init(&err);
    DBusConnection* conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!conn || dbus_error_is_set(&err)) { dbus_error_free(&err); return res; }

    dbus_bus_add_match(conn, "type='signal',interface='org.freedesktop.portal.Request',member='Response'", &err);
    dbus_connection_flush(conn);
    const char* dest = "org.freedesktop.portal.Desktop";
    const char* path = "/org/freedesktop/portal/desktop";
    const char* iface = "org.freedesktop.portal.ScreenCast";
    static uint32_t s_seq = 0; std::string pid_s = std::to_string(getpid()) + "_" + std::to_string(++s_seq);

    auto call_req = [&](DBusMessage* m, std::string& req_path) -> DBusMessage* {
        DBusMessage* rep = dbus_connection_send_with_reply_and_block(conn, m, 5000, &err);
        dbus_message_unref(m);
        if (!rep || dbus_error_is_set(&err)) { dbus_error_free(&err); if (rep) dbus_message_unref(rep); return nullptr; }
        const char* rp = nullptr;
        dbus_message_get_args(rep, &err, DBUS_TYPE_OBJECT_PATH, &rp, DBUS_TYPE_INVALID);
        if (rp) req_path = rp;
        dbus_message_unref(rep);
        if (req_path.empty()) return nullptr;
        uint32_t code = 2;
        DBusMessage* sig = wait_portal_response(conn, req_path, code);
        if (!sig || code != 0) {
            res.cancelled = sig && code == 1;
            if (sig) dbus_message_unref(sig);
            return nullptr;
        }
        return sig;
    };

    // 1. CreateSession
    DBusMessage* m1 = dbus_message_new_method_call(dest, path, iface, "CreateSession");
    DBusMessageIter i1, d1; dbus_message_iter_init_append(m1, &i1);
    dbus_message_iter_open_container(&i1, DBUS_TYPE_ARRAY, "{sv}", &d1);
    std::string ht1 = "asl_cs_" + pid_s, st1 = "asl_sess_" + pid_s;
    append_dict_str(&d1, "handle_token", ht1.c_str());
    append_dict_str(&d1, "session_handle_token", st1.c_str());
    dbus_message_iter_close_container(&i1, &d1);
    std::string rp1, sess_handle;
    DBusMessage* s1 = call_req(m1, rp1);
    if (!s1) return res;
    {
        DBusMessageIter it, arr;
        dbus_message_iter_init(s1, &it); dbus_message_iter_next(&it);
        if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&it, &arr);
            while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter e, v; const char* k = nullptr;
                dbus_message_iter_recurse(&arr, &e);
                dbus_message_iter_get_basic(&e, &k); dbus_message_iter_next(&e);
                dbus_message_iter_recurse(&e, &v);
                if (k && std::string(k) == "session_handle" && dbus_message_iter_get_arg_type(&v) == DBUS_TYPE_STRING) {
                    const char* sh = nullptr; dbus_message_iter_get_basic(&v, &sh);
                    if (sh) sess_handle = sh;
                }
                dbus_message_iter_next(&arr);
            }
        }
        dbus_message_unref(s1);
    }
    if (sess_handle.empty()) return res;

    // 2. SelectSources (MONITOR=1, cursor EMBEDDED=2, persist_mode=2)
    DBusMessage* m2 = dbus_message_new_method_call(dest, path, iface, "SelectSources");
    DBusMessageIter i2, d2; dbus_message_iter_init_append(m2, &i2);
    const char* sh_c = sess_handle.c_str();
    dbus_message_iter_append_basic(&i2, DBUS_TYPE_OBJECT_PATH, &sh_c);
    dbus_message_iter_open_container(&i2, DBUS_TYPE_ARRAY, "{sv}", &d2);
    std::string ht2 = "asl_ss_" + pid_s;
    append_dict_str(&d2, "handle_token", ht2.c_str());
    append_dict_u32(&d2, "types", 1);
    append_dict_bool(&d2, "multiple", FALSE);
    append_dict_u32(&d2, "cursor_mode", 2);
    append_dict_u32(&d2, "persist_mode", 2);
    if (!prev_token.empty()) append_dict_str(&d2, "restore_token", prev_token.c_str());
    dbus_message_iter_close_container(&i2, &d2);
    std::string rp2;
    DBusMessage* s2 = call_req(m2, rp2);
    if (!s2) return res;
    dbus_message_unref(s2);

    // 3. Start
    DBusMessage* m3 = dbus_message_new_method_call(dest, path, iface, "Start");
    DBusMessageIter i3, d3; dbus_message_iter_init_append(m3, &i3);
    dbus_message_iter_append_basic(&i3, DBUS_TYPE_OBJECT_PATH, &sh_c);
    const char* parent_w = "";
    dbus_message_iter_append_basic(&i3, DBUS_TYPE_STRING, &parent_w);
    dbus_message_iter_open_container(&i3, DBUS_TYPE_ARRAY, "{sv}", &d3);
    std::string ht3 = "asl_st_" + pid_s;
    append_dict_str(&d3, "handle_token", ht3.c_str());
    dbus_message_iter_close_container(&i3, &d3);
    std::string rp3;
    DBusMessage* s3 = call_req(m3, rp3);
    if (!s3) return res;
    {
        DBusMessageIter it, arr;
        dbus_message_iter_init(s3, &it); dbus_message_iter_next(&it);
        if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&it, &arr);
            while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter e, v; const char* k = nullptr;
                dbus_message_iter_recurse(&arr, &e);
                dbus_message_iter_get_basic(&e, &k); dbus_message_iter_next(&e);
                dbus_message_iter_recurse(&e, &v);
                if (k && std::string(k) == "restore_token" && dbus_message_iter_get_arg_type(&v) == DBUS_TYPE_STRING) {
                    const char* tok = nullptr; dbus_message_iter_get_basic(&v, &tok);
                    if (tok) res.restore_token = tok;
                } else if (k && std::string(k) == "streams" && dbus_message_iter_get_arg_type(&v) == DBUS_TYPE_ARRAY) {
                    DBusMessageIter st_arr, st_tup;
                    dbus_message_iter_recurse(&v, &st_arr);
                    if (dbus_message_iter_get_arg_type(&st_arr) == DBUS_TYPE_STRUCT) {
                        dbus_message_iter_recurse(&st_arr, &st_tup);
                        if (dbus_message_iter_get_arg_type(&st_tup) == DBUS_TYPE_UINT32)
                            dbus_message_iter_get_basic(&st_tup, &res.node_id);
                    }
                }
                dbus_message_iter_next(&arr);
            }
        }
        dbus_message_unref(s3);
    }
    if (res.node_id == 0) return res;

    // 4. OpenPipeWireRemote
    DBusMessage* m4 = dbus_message_new_method_call(dest, path, iface, "OpenPipeWireRemote");
    DBusMessageIter i4, d4; dbus_message_iter_init_append(m4, &i4);
    dbus_message_iter_append_basic(&i4, DBUS_TYPE_OBJECT_PATH, &sh_c);
    dbus_message_iter_open_container(&i4, DBUS_TYPE_ARRAY, "{sv}", &d4);
    dbus_message_iter_close_container(&i4, &d4);
    DBusMessage* r4 = dbus_connection_send_with_reply_and_block(conn, m4, 5000, &err);
    dbus_message_unref(m4);
    if (r4 && !dbus_error_is_set(&err)) {
        int fd = -1;
        if (dbus_message_get_args(r4, &err, DBUS_TYPE_UNIX_FD, &fd, DBUS_TYPE_INVALID) && fd >= 0) {
            res.pw_fd = fd;
            res.ok = true;
        }
    }
    if (r4) dbus_message_unref(r4);
    dbus_error_free(&err);
    return res;
}

} // namespace asl::portal
