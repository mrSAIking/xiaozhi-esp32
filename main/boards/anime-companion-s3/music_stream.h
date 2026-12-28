#pragma once
#include <atomic>
#include <string>
#include "audio_service.h"
namespace music {
using Update = void (*)(const char*);
struct Listing {
    std::string etag;
    unsigned wait_seconds = 0;
    bool unchanged = false;
};
using Duration = void (*)(int ms, bool estimated);
const char* Stream(const std::string& url, AudioService& audio, const std::atomic<bool>& cancel,
                   Update update, Duration duration = nullptr);
const char* Discover(const std::string& url, std::string& data, const std::atomic<bool>& cancel,
                     Listing& reply);
}  // namespace music
