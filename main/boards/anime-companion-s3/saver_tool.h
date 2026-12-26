#pragma once
#include "display_intent.h"
#include "mcp_server.h"

namespace aura::saver {
template<class Handler>
void RegisterDisplayTool(McpServer& server, Handler handle) {
    server.AddTool("self.display.set_mode",
        "Open or close Aura's display. mode: screensaver = saved preference, custom_image or wallpaper = "
        "stored image, calendar = Calendar Showcase, ai or home = close screen saver and return home, "
        "timer = existing countdown. Call before replying. Explicit modes do not change preferences.",
        PropertyList({Property("mode", kPropertyTypeString).SetMaxLength(16)}),
        [handle](const PropertyList& props) -> ToolResult {
            const auto mode = props["mode"].value<std::string>();
            using A = voice::DisplayAction;
            if (mode=="screensaver" || mode=="screen_saver") return handle(A::Saver);
            if (mode=="calendar") return handle(A::Calendar);
            if (mode=="custom_image" || mode=="wallpaper") return handle(A::Image);
            if (mode=="ai" || mode=="home") return handle(A::Home);
            if (mode=="timer") return handle(A::Show);
            return std::unexpected("Choose screensaver, custom_image, calendar, home, ai or timer");
        });
}
} // namespace aura::saver
