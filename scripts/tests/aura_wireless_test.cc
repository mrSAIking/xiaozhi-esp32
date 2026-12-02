#include "wireless_events.h"
#include <cassert>
#include <cstring>
int main(){
    using wireless::AllowedEvent;
    assert(!AllowedEvent("Authorization: Bearer %s"));
    assert(!AllowedEvent("POST https://user:password@example.com?q=secret"));
    assert(!AllowedEvent("User said %s"));
    auto e=AllowedEvent("WiFi disconnected, reason=%d &token=supersecret");
    assert(e && !std::strcmp(e->literal,"WiFi disconnected") && e->severity=='W');
    assert(!AllowedEvent(nullptr));
}
