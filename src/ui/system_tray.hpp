#pragma once
#include <memory>
#include <string>

namespace asl {

enum class TrayAction { None, Open, Disconnect, Quit };

struct TrayLabels {
    std::string tooltip;
    std::string open;
    std::string disconnect;
    std::string quit;

    bool operator==(const TrayLabels&) const = default;
};

class SystemTray {
public:
    SystemTray();
    ~SystemTray();
    SystemTray(const SystemTray&) = delete;
    SystemTray& operator=(const SystemTray&) = delete;

    bool init(const std::string& icon_png_path);
    void shutdown();
    bool available() const;
    void update(const TrayLabels& labels, bool streaming);
    TrayAction poll();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace asl
