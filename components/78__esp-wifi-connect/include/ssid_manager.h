#ifndef SSID_MANAGER_H
#define SSID_MANAGER_H

#include <cstdint>
#include <esp_err.h>
#include <string>
#include <mutex>
#include <vector>

struct SsidItem {
    std::string ssid;
    std::string password;
    // 0 = unknown. 1-14 = 2.4 GHz, 36-177 = 5 GHz. The ranges do not overlap,
    // so one uint8_t NVS key (channel / channelN) covers both bands.
    uint8_t channel = 0;
};

class SsidManager {
public:
    static SsidManager& GetInstance() {
        static SsidManager instance;
        return instance;
    }

    esp_err_t AddSsid(const std::string& ssid, const std::string& password, uint8_t channel = 0);
    void UpdateSsidChannel(const std::string& ssid, uint8_t channel);
    void RemoveSsid(int index);
    void SetDefaultSsid(int index);
    void Clear();
    std::vector<SsidItem> GetSsidList() const { std::lock_guard lock(mutex_); return ssid_list_; }
    std::vector<uint8_t> GetSavedChannels() const;

private:
    SsidManager();
    ~SsidManager();

    void LoadFromNvs();
    esp_err_t SaveToNvs();

    mutable std::mutex mutex_;
    std::vector<SsidItem> ssid_list_;
};

#endif // SSID_MANAGER_H
