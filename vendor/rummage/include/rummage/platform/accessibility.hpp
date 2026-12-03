#pragma once
#include <memory>

#include "rummage/core/accessibility.hpp"
#include "rummage/core/event_loop.hpp"
#include "rummage/ui/seat.hpp"

namespace rummage::platform {
// Native AT-SPI bridge. Bus discovery and registration are asynchronous. All methods and
// immutable frame snapshots are handled on the UI event loop; no toolkit dependency.
class Accessibility {
public:
    explicit Accessibility(core::EventLoop& loop);
    ~Accessibility();
    Accessibility(const Accessibility&) = delete;
    Accessibility& operator=(const Accessibility&) = delete;
    [[nodiscard]] bool active() const;
    void set_ready_handler(std::function<void()> handler);
    void update_window(std::string id, std::string title, std::vector<core::AccessibleNode> nodes,
                       bool focused = false);
    void remove_window(const std::string& id);
    // Preserves key/IME order while letting AT-SPI listeners consume shortcuts.
    // Calls continuation on the UI loop unless a listener consumed this key.
    void dispatch_key(const ui::KeyEvent& event, std::function<void()> continuation);
    // Put pointer/accessibility UI actions in the same order as pending keys.
    // With no pending key this runs immediately; actions never notify key listeners.
    void dispatch_action(std::function<void()> action);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace rummage::platform
