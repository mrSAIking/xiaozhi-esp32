#include "ssid_manager.h"

#include <algorithm>
#include <esp_log.h>
#include <nvs_flash.h>

#define TAG "SsidManager"
#define NVS_NAMESPACE "wifi"
#define MAX_WIFI_SSID_COUNT 10

static std::string MakeWifiKey(const char* prefix, int index) {
    if (index <= 0) {
        return prefix;
    }
    return std::string(prefix) + std::to_string(index);
}

SsidManager::SsidManager() {
    LoadFromNvs();
}

SsidManager::~SsidManager() {
}

void SsidManager::Clear() {
    std::lock_guard lock(mutex_);
    auto previous = ssid_list_;
    ssid_list_.clear();
    if (SaveToNvs() != ESP_OK) ssid_list_.swap(previous);
}

void SsidManager::LoadFromNvs() {
    ssid_list_.clear();

    // Load ssid / password / channel from NVS namespace "wifi"
    // ssid, ssid1, ... ssid9
    // password, password1, ... password9
    // channel, channel1, ... channel9 (uint8, optional; missing means unknown)
    nvs_handle_t nvs_handle;
    auto ret = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle);
    if (ret != ESP_OK) {
        // The namespace doesn't exist, just return
        ESP_LOGW(TAG, "NVS namespace %s doesn't exist", NVS_NAMESPACE);
        return;
    }
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    // One NVS value makes the network list atomic across power loss and failed writes.
    // Older firmware stored independent keys. Import them until the first successful save.
    size_t bytes = 0;
    ret = nvs_get_blob(nvs_handle, "networks_v1", nullptr, &bytes);
    if (ret == ESP_OK && bytes > 0 && bytes <= 1 + MAX_WIFI_SSID_COUNT * 100) {
        std::vector<uint8_t> packed(bytes);
        ret = nvs_get_blob(nvs_handle, "networks_v1", packed.data(), &bytes);
        std::vector<SsidItem> saved;
        size_t pos = 1;
        while (ret == ESP_OK && pos + 3 <= bytes && saved.size() < packed[0]) {
            size_t name = packed[pos++], password = packed[pos++];
            uint8_t channel = packed[pos++];
            if (!name || name > 32 || password > 64 || pos + name + password > bytes) break;
            const char* data = reinterpret_cast<const char*>(packed.data() + pos);
            saved.push_back({std::string(data,name),std::string(data+name,password),channel});
            pos += name + password;
        }
        if (ret == ESP_OK && saved.size() <= MAX_WIFI_SSID_COUNT && saved.size() == packed[0] && pos == bytes) {
            ssid_list_.swap(saved);
            nvs_close(nvs_handle);
            return;
        }
        ESP_LOGW(TAG, "Invalid saved network list; trying legacy records");
    }
#endif
    for (int i = 0; i < MAX_WIFI_SSID_COUNT; i++) {
        auto ssid_key = MakeWifiKey("ssid", i);
        auto password_key = MakeWifiKey("password", i);
        auto channel_key = MakeWifiKey("channel", i);

        char ssid[33];
        char password[65];
        size_t length = sizeof(ssid);
        if (nvs_get_str(nvs_handle, ssid_key.c_str(), ssid, &length) != ESP_OK) {
            continue;
        }
        length = sizeof(password);
        if (nvs_get_str(nvs_handle, password_key.c_str(), password, &length) != ESP_OK) {
            continue;
        }
        uint8_t channel = 0;
        nvs_get_u8(nvs_handle, channel_key.c_str(), &channel);
        ssid_list_.push_back({ssid, password, channel});
    }
    nvs_close(nvs_handle);
}

esp_err_t SsidManager::SaveToNvs() {
    nvs_handle_t nvs_handle;
    auto err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) return err;
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
    std::vector<uint8_t> packed{static_cast<uint8_t>(ssid_list_.size())};
    for (const auto& item : ssid_list_) {
        packed.push_back(item.ssid.size());
        packed.push_back(item.password.size());
        packed.push_back(item.channel);
        packed.insert(packed.end(), item.ssid.begin(), item.ssid.end());
        packed.insert(packed.end(), item.password.begin(), item.password.end());
    }
    err = nvs_set_blob(nvs_handle, "networks_v1", packed.data(), packed.size());
#else
    for (int i = 0; i < MAX_WIFI_SSID_COUNT && err == ESP_OK; i++) {
        auto ssid_key = MakeWifiKey("ssid", i);
        auto password_key = MakeWifiKey("password", i);
        auto channel_key = MakeWifiKey("channel", i);

        if (i < ssid_list_.size()) {
            err = nvs_set_str(nvs_handle, ssid_key.c_str(), ssid_list_[i].ssid.c_str());
            if (err == ESP_OK) err = nvs_set_str(nvs_handle, password_key.c_str(), ssid_list_[i].password.c_str());
            if (err == ESP_OK) err = nvs_set_u8(nvs_handle, channel_key.c_str(), ssid_list_[i].channel);
        } else {
            for (const auto* key : {&ssid_key, &password_key, &channel_key}) {
                err = nvs_erase_key(nvs_handle, key->c_str());
                if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
                if (err != ESP_OK) break;
            }
        }
    }
#endif
    if (err == ESP_OK) err = nvs_commit(nvs_handle);
    nvs_close(nvs_handle);
    return err;
}

esp_err_t SsidManager::AddSsid(const std::string& ssid, const std::string& password, uint8_t channel) {
    if (ssid.empty() || ssid.size() > 32 || password.size() > 64) return ESP_ERR_INVALID_ARG;
    std::lock_guard lock(mutex_);
    auto previous = ssid_list_;
    auto match = std::find_if(ssid_list_.begin(),ssid_list_.end(),
                              [&](const auto& item){ return item.ssid == ssid; });
    if (match != ssid_list_.end()) {
        if (!channel) channel = match->channel;
        ssid_list_.erase(match);
    } else if (ssid_list_.size() >= MAX_WIFI_SSID_COUNT) {
        ssid_list_.pop_back();
    }
    ssid_list_.insert(ssid_list_.begin(), {ssid,password,channel});
    auto err = SaveToNvs();
    if (err != ESP_OK) ssid_list_.swap(previous);
    return err;
}

void SsidManager::UpdateSsidChannel(const std::string& ssid, uint8_t channel) {
    std::lock_guard lock(mutex_);
    if (channel == 0) {
        return;
    }
    for (auto& item : ssid_list_) {
        if (item.ssid != ssid) {
            continue;
        }
        if (item.channel != channel) {
            ESP_LOGI(TAG, "Updated channel for %s: %u -> %u", ssid.c_str(), item.channel, channel);
            auto previous = item.channel;
            item.channel = channel;
            if (SaveToNvs() != ESP_OK) item.channel = previous;
        }
        return;
    }
}

void SsidManager::RemoveSsid(int index) {
    std::lock_guard lock(mutex_);
    if (index < 0 || index >= ssid_list_.size()) {
        ESP_LOGW(TAG, "Invalid index %d", index);
        return;
    }
    auto previous = ssid_list_;
    ssid_list_.erase(ssid_list_.begin() + index);
    if (SaveToNvs() != ESP_OK) ssid_list_.swap(previous);
}

void SsidManager::SetDefaultSsid(int index) {
    std::lock_guard lock(mutex_);
    if (index < 0 || index >= ssid_list_.size()) {
        ESP_LOGW(TAG, "Invalid index %d", index);
        return;
    }
    // Move the ssid at index to the front of the list
    auto previous = ssid_list_;
    auto item = ssid_list_[index];
    ssid_list_.erase(ssid_list_.begin() + index);
    ssid_list_.insert(ssid_list_.begin(), item);
    if (SaveToNvs() != ESP_OK) ssid_list_.swap(previous);
}

std::vector<uint8_t> SsidManager::GetSavedChannels() const {
    std::lock_guard lock(mutex_);
    std::vector<uint8_t> channels;
    for (const auto& item : ssid_list_) {
        if (item.channel == 0) {
            continue;
        }
        if (std::find(channels.begin(), channels.end(), item.channel) == channels.end()) {
            channels.push_back(item.channel);
        }
    }
    return channels;
}
