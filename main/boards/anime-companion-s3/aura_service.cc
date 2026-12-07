#include "aura_service.h"
#include "aura_search.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <string>
#include <span>
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "provider_request.h"
using std::string;

namespace aura {
namespace {
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
Json parse(const string& s) { return Json(cJSON_Parse(s.c_str()), cJSON_Delete); }
string serialize(cJSON* j) {
    char* s = cJSON_PrintUnformatted(j);
    string out = s ? s : "";
    cJSON_free(s);
    return out;
}
const cJSON* field(const cJSON* j, const char* k) { return cJSON_GetObjectItemCaseSensitive(j, k); }
string str(const cJSON* j, const char* k) {
    auto* v = field(j, k);
    return cJSON_IsString(v) ? v->valuestring : "";
}
bool flag(const cJSON* j, const char* k) { return cJSON_IsTrue(field(j, k)); }
double num(const cJSON* j, const char* k) { return cJSON_GetNumberValue(field(j, k)); }
void add(cJSON* j, const char* k, const string& s) { cJSON_AddStringToObject(j, k, s.c_str()); }
void number(cJSON* j, const char* k, double v) { cJSON_AddNumberToObject(j, k, v); }
struct Zone {
    const char* name;
    const char* rule;
};
constexpr Zone zones[] = {
#include "aura_zones.inc"
};
const char* rule(const string& name) {
    const auto* match = std::lower_bound(std::begin(zones), std::end(zones), name,
        [](const Zone& zone, const string& value) { return zone.name < value; });
    return match != std::end(zones) && name == match->name ? match->rule : nullptr;
}
struct Transition {
    uint32_t utc;
    int16_t minutes;
};
struct ZoneTransitions {
    const char* name;
    std::span<const Transition> offsets;
};
#include "aura_zone_transitions.inc"
void apply_zone(const string& name, time_t now) {
    const char* next = rule(name);
    char fixed[24];
    for (const auto& zone : zone_transitions) {
        if (name != zone.name || now < zone.offsets.front().utc || now >= zone.offsets.back().utc)
            continue;
        auto i = std::upper_bound(zone.offsets.begin(), zone.offsets.end(), now,
            [](time_t t, const Transition& transition) { return t < transition.utc; });
        int minutes = std::abs(int((i - 1)->minutes));
        snprintf(fixed, sizeof(fixed), "LOC%c%d:%02d",
                 (i - 1)->minutes > 0 ? '-' : '+', minutes / 60, minutes % 60);
        next = fixed;
        break;
    }
    auto current = getenv("TZ");
    if (next && (!current || std::strcmp(current, next) != 0) && setenv("TZ", next, 1) == 0)
        tzset();
}
struct Config {
    string key, city, country, units = "metric", zone = "Asia/Kolkata";
    double lat = NAN, lon = NAN;
    bool enabled = false, automatic = true, h24 = false;
};
Config cfg;
std::mutex mu, ntp_mu;
std::atomic<bool> online{false};
std::atomic<uint32_t> synchronized_at{0};
bool ntp_running = false;
std::atomic<bool> manual_complete{false};
int64_t next_fetch = 0, last_update = 0;
unsigned generation = 0, weather_calls = 0, clock_calls = 0;
time_t provider_success = 0;
int weather_http = 0;
time_t attempted = 0, clock_call_at = 0, weather_call_at = 0;
string weather_error;
time_t timestamp() {
    auto t = time(nullptr);
    return t > 1700000000 ? t : 0;
}
string cached, choices = "[]", status = "Weather is off";
Connection weather_connection = Connection::Connecting;
enum class Job { None, Search, Fetch, Validate };
struct Request {
    Job type = Job::None;
    Config settings;
    unsigned version = 0;
    unsigned lookup = 0;
};
Request pending;
unsigned lookup_id = 0;
string lookup_status;
string lookup_results = "[]";
TaskHandle_t worker = nullptr;
int64_t now() { return esp_timer_get_time() / 1000000; }
bool coord(double lat, double lon) {
    return std::isfinite(lat) && std::isfinite(lon) && std::abs(lat) <= 90 && std::abs(lon) <= 180;
}
bool clean(const string& s, size_t max) {
    return s.size() <= max &&
           std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; });
}
bool hex(const string& s) {
    return s.size() == 32 &&
           std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isxdigit(c); });
}
cJSON* settings(const Config& c) {
    auto* j = cJSON_CreateObject();
    add(j, "city", c.city);
    add(j, "country", c.country);
    add(j, "units", c.units);
    add(j, "zone", c.zone);
    cJSON_AddBoolToObject(j, "enabled", c.enabled);
    cJSON_AddBoolToObject(j, "automatic", c.automatic);
    cJSON_AddBoolToObject(j, "h24", c.h24);
    if (coord(c.lat, c.lon)) {
        number(j, "lat", c.lat);
        number(j, "lon", c.lon);
    }
    return j;
}
bool save(const Config& c) {
    Json j(settings(c), cJSON_Delete);
    add(j.get(), "key", c.key);
    auto raw = serialize(j.get());
    nvs_handle_t h;
    if (raw.empty() || nvs_open("aura_services", NVS_READWRITE, &h) != ESP_OK)
        return false;
    auto err = nvs_set_str(h, "config", raw.c_str());
    if (err == ESP_OK)
        err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}
void load() {
    nvs_handle_t h;
    if (nvs_open("aura_services", NVS_READWRITE, &h) != ESP_OK)
        return;
    size_t n = 0;
    if (nvs_get_str(h, "config", nullptr, &n) == ESP_OK && n && n <= 2048) {
        string raw(n, '\0');
        if (nvs_get_str(h, "config", raw.data(), &n) == ESP_OK) {
            auto j = parse(raw);
            if (j) {
                cfg.city = str(j.get(), "city");
                cfg.key = str(j.get(), "key");
                cfg.country = str(j.get(), "country");
                cfg.units = str(j.get(), "units");
                if (field(j.get(), "verifier")) {
                    cJSON_DeleteItemFromObject(j.get(), "verifier");
                    auto migrated = serialize(j.get());
                    if (!migrated.empty() && nvs_set_str(h, "config", migrated.c_str()) == ESP_OK)
                        nvs_commit(h);
                }
                cfg.zone = str(j.get(), "zone");
                if (!rule(cfg.zone))
                    cfg.zone = "Asia/Kolkata";
                cfg.lat = cJSON_GetNumberValue(field(j.get(), "lat"));
                cfg.lon = cJSON_GetNumberValue(field(j.get(), "lon"));
                cfg.enabled = flag(j.get(), "enabled");
                cfg.automatic = flag(j.get(), "automatic");
                cfg.h24 = flag(j.get(), "h24");
            }
        }
    }
    nvs_close(h);
}
void sync(bool start, bool force = false) {
    std::lock_guard lock(ntp_mu);
    if (ntp_running && (!start || force)) {
        esp_netif_sntp_deinit();
        ntp_running = false;
    }
    if (start && !ntp_running) {
        esp_sntp_config_t c = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
#if CONFIG_LWIP_SNTP_MAX_SERVERS > 1
        c.num_of_servers = 2;
        c.servers[1] = "time.google.com";
#endif
        c.sync_cb = [](struct timeval* tv) {
            synchronized_at.store(tv->tv_sec);
            manual_complete = true;
        };
        ntp_running = esp_netif_sntp_init(&c) == ESP_OK;
    }
}
bool has_location(const Config& c) {
    return coord(c.lat, c.lon) || !c.city.empty();
}
cJSON* clock_locked() {
    auto* j = cJSON_CreateObject();
    add(j, "zone", cfg.zone);
    auto stamp = synchronized_at.load();
    cJSON_AddBoolToObject(j, "synchronized", stamp > 0);
    number(j, "last_sync", stamp);
    if (!stamp)
        return j;
    time_t t = time(nullptr);
    apply_zone(cfg.zone, t);
    number(j, "epoch", t);
    tm local{};
    localtime_r(&t, &local);
    char value[64];
    for (auto pair : {std::pair{"time", cfg.h24 ? "%H:%M:%S" : "%I:%M:%S %p"},
                      {"date", "%Y-%m-%d"},
                      {"weekday", "%A"}}) {
        if (strftime(value, sizeof(value), pair.second, &local))
            add(j, pair.first, value);
    }
    tm utc{};
    gmtime_r(&t, &utc);
    int days = local.tm_year == utc.tm_year ? local.tm_yday - utc.tm_yday
                                          : local.tm_year > utc.tm_year ? 1 : -1;
    int minutes = 1440 * days + 60 * (local.tm_hour - utc.tm_hour) + local.tm_min - utc.tm_min;
    number(j, "offset_minutes", minutes);
    int magnitude = std::abs(minutes);
    snprintf(value, sizeof(value), "UTC%c%02d:%02d", minutes < 0 ? '-' : '+', magnitude / 60,
             magnitude % 60);
    add(j, "offset", value);
    return j;
}
string escape(const string& in) {
    constexpr char h[] = "0123456789ABCDEF";
    string out;
    for (unsigned char c : in) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '.' || c == '_' || c == '~')
            out += char(c);
        else {
            out += '%';
            out += h[c >> 4];
            out += h[c & 15];
        }
    }
    return out;
}
Json fetch(const string& url, string& error, int& code) {
    string body;
    if (!ProviderRequest(url, body, code)) {
        error = code == 401   ? "OpenWeather HTTP 401: invalid key or activation pending"
                : code == 429 ? "OpenWeather rate limit"
                : code == 404 ? "Location unavailable"
                : code == -2  ? "OpenWeather request timed out"
                : code <= 0   ? "Internet or TLS connection unavailable"
                              : "OpenWeather service error";
        return parse("");
    }
    auto j = parse(body);
    if (!j)
        error = "Invalid OpenWeather response";
    return j;
}
string lookup(Request r, string& results, string& weather, int& code) {
    auto& c = r.settings;
    string error;
    if (r.type == Job::Search || !coord(c.lat, c.lon)) {
        auto locations = fetch("https://api.openweathermap.org/geo/1.0/direct?limit=5&q=" +
                                   escape(c.city + (c.country.empty() ? "" : "," + c.country)) +
                                   "&appid=" + escape(c.key),
                               error, code);
        if (!locations)
            return error;
        if (!cJSON_IsArray(locations.get()))
            return "Invalid OpenWeather location list";
        Json list(cJSON_CreateArray(), cJSON_Delete);
        for (auto* p = locations->child; p; p = p->next) {
            double a = num(p, "lat"), b = num(p, "lon");
            if (!coord(a, b) || str(p, "name").empty())
                continue;
            auto* v = cJSON_CreateObject();
            for (auto k : {"name", "country", "state"})
                add(v, k, str(p, k));
            number(v, "lat", a);
            number(v, "lon", b);
            cJSON_AddItemToArray(list.get(), v);
        }
        results = serialize(list.get());
        if (!list->child)
            return "No matching city";
        if (r.type == Job::Search)
            return "City search complete";
        if (list->child->next)
            return "Multiple cities match. Select a search result.";
        c.lat = num(list->child, "lat");
        c.lon = num(list->child, "lon");
    }
    auto data =
        fetch("https://api.openweathermap.org/data/2.5/weather?lat=" + std::to_string(c.lat) +
                  "&lon=" + std::to_string(c.lon) + "&units=" + c.units + "&appid=" + escape(c.key),
              error, code);
    if (!data)
        return error;
    auto* main = field(data.get(), "main");
    auto* sys = field(data.get(), "sys");
    auto* wind = field(data.get(), "wind");
    auto desc = str(cJSON_GetArrayItem(field(data.get(), "weather"), 0), "description");
    if (desc.empty() || str(data.get(), "name").empty())
        return "Incomplete weather response";
    Json out(cJSON_CreateObject(), cJSON_Delete);
    for (auto k : {"temp", "feels_like", "humidity", "temp_min", "temp_max"}) {
        double v = num(main, k);
        if (!std::isfinite(v))
            return "Incomplete weather response";
        number(out.get(), k, v);
    }
    for (auto k : {"sunrise", "sunset"}) {
        double v = num(sys, k);
        if (!std::isfinite(v))
            return "Incomplete weather response";
        number(out.get(), k, v);
    }
    double t = num(data.get(), "dt"), w = num(wind, "speed");
    if (!std::isfinite(t) || !std::isfinite(w))
        return "Incomplete weather response";
    number(out.get(), "observed_at", t);
    number(out.get(), "wind_speed", w);
    number(out.get(), "latitude", c.lat);
    number(out.get(), "longitude", c.lon);
    add(out.get(), "location", str(data.get(), "name"));
    add(out.get(), "country", str(sys, "country"));
    add(out.get(), "description", desc);
    add(out.get(), "temperature_unit", c.units == "metric" ? "C" : "F");
    add(out.get(), "wind_unit", c.units == "metric" ? "m/s" : "mph");
    weather = serialize(out.get());
    return "Updated";
}
void process_weather() {
    Request r;
    {
        std::lock_guard lock(mu);
        if (!online.load())
            return;
        if (pending.type != Job::None) {
            r = std::move(pending);
            pending = {};
        } else if (cfg.enabled && !cfg.key.empty() && next_fetch >= 0 && now() >= next_fetch) {
            r = {has_location(cfg) ? Job::Fetch : Job::Validate, cfg, generation};
            if (r.type == Job::Validate) {
                // Check access to the current-weather endpoint without assigning a home city.
                r.settings.lat = 51.5074;
                r.settings.lon = -0.1278;
            }
        } else
            return;
        if (r.type == Job::Search && r.lookup == lookup_id)
            lookup_status = "Searching";
        else if (r.type != Job::Search) {
            status = "Updating";
            if (weather_connection != Connection::Connected)
                weather_connection = Connection::Connecting;
        }
    }
    string results, weather;
    int code = 0;
    const auto started = timestamp();
    auto msg = lookup(r, results, weather, code);
    std::lock_guard lock(mu);
    if (r.version != generation)
        return;
    if (r.type == Job::Search) {
        if (r.lookup == lookup_id) {
            lookup_results = results.empty() ? "[]" : std::move(results);
            lookup_status = msg;
        }
        return;
    }
    status = msg;
    attempted = started;
    weather_http = code;
    const bool success = !weather.empty() || msg == "No matching city" ||
                         msg == "Multiple cities match. Select a search result.";
    weather_connection = ProviderConnection(success, code);
    if (success) {
        provider_success = timestamp();
        weather_error.clear();
    } else {
        weather_error = msg;
    }
    ESP_LOGI("AuraServices", "OpenWeather request at=%lld http=%d success=%d", (long long)attempted,
             code, success);
    if (!results.empty())
        choices = results;
    if (r.type == Job::Validate) {
        next_fetch = success ? -1 : now() + 90;
    } else if (r.type == Job::Fetch) {
        next_fetch = now() + (weather.empty() ? 90 : 720);
        if (!weather.empty()) {
            cached = weather;
            last_update = time(nullptr) > 1700000000 ? time(nullptr) : 0;
        } else
            cached.clear();
    }
}
void task(void*) {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
        process_weather();
        ValidateSearchConnection();
        bool stop;
        {
            std::lock_guard lock(mu);
            apply_zone(cfg.zone, time(nullptr));
            stop = !cfg.automatic && manual_complete.exchange(false);
        }
        if (stop)
            sync(false);
    }
}
}  // namespace
void Init() {
    load();
    if (cfg.enabled)
        status = cfg.key.empty()    ? "API key required"
                 : !has_location(cfg) ? "City or coordinates required"
                                    : "Waiting for home Wi-Fi";
    apply_zone(cfg.zone, time(nullptr));
    if (xTaskCreate(task, "aura-weather", 8192, nullptr, 1, &worker) != pdPASS) {
        worker = nullptr;
        weather_connection = Connection::Failed;
    }
}
bool IsOnline() { return online.load(); }
void Online(bool connected) {
    const bool changed = online.exchange(connected) != connected;
    bool automatic;
    {
        std::lock_guard lock(mu);
        automatic = cfg.automatic;
        if (changed) {
            ++generation;
            pending = {};
            if (lookup_id && !connected)
                lookup_status = "Home Wi-Fi disconnected. Search again once Aura reconnects.";
            next_fetch = 0;
            weather_connection = worker ? Connection::Connecting : Connection::Failed;
            weather_error.clear();
            cached.clear();
        }
    }
    if (changed)
        SearchNetworkChanged();
    sync(connected && automatic);
    if (connected && worker)
        xTaskNotifyGive(worker);
}
bool ReadCalendarTime(calendar::DateTime& date) {
    std::unique_lock lock(mu, std::try_to_lock);
    if (!lock)
        return false;
    date = {};
    if (synchronized_at.load() != 0) {
        const auto now = time(nullptr);
        tm local{};
        apply_zone(cfg.zone, now);
        if (localtime_r(&now, &local)) {
            date = {local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                    local.tm_wday, local.tm_hour, local.tm_min};
        }
    }
    return true;
}

cJSON* Clock() {
    std::lock_guard lock(mu);
    ++clock_calls;
    clock_call_at = timestamp();
    ESP_LOGI("AuraServices", "self.time.get_current SNTP at=%lld calls=%u synchronized=%d",
             (long long)clock_call_at, clock_calls, synchronized_at.load() != 0);
    return clock_locked();
}
cJSON* Weather() {
    std::lock_guard lock(mu);
    ++weather_calls;
    weather_call_at = timestamp();
    const bool available =
        cfg.enabled && !cfg.key.empty() && online && !cached.empty() && now() < next_fetch;
    ESP_LOGI("AuraServices", "self.weather.get_current OpenWeather at=%lld calls=%u available=%d",
             (long long)weather_call_at, weather_calls, available);
    if (available)
        return parse(cached).release();
    auto* j = cJSON_CreateObject();
    if (worker && cfg.enabled && online)
        xTaskNotifyGive(worker);
    add(j, "status",
        !cfg.enabled          ? "Disabled"
        : !online             ? "Offline"
        : !has_location(cfg)  ? "Select a city in the Aura dashboard"
        : status == "Updated" ? "Awaiting fresh observation"
                              : status);
    return j;
}
cJSON* Snapshot(bool home) {
    std::lock_guard lock(mu);
    auto* j = settings(cfg);
    cJSON_AddBoolToObject(j, "home", home);
    cJSON_AddBoolToObject(j, "key_saved", !cfg.key.empty());
    add(j, "firmware", esp_app_get_description()->version);
    add(j, "weather_status",
        ConnectionStatus(cfg.enabled, !cfg.key.empty(), online.load(), weather_connection));
    if (cfg.enabled && !cfg.key.empty() && online) {
        if (weather_connection == Connection::InvalidKey)
            add(j, "weather_detail", "Check the OpenWeather key and allow time for activation.");
        else if (weather_connection == Connection::Failed)
            add(j, "weather_detail", weather_error);
        else if (weather_connection == Connection::Connected && !has_location(cfg))
            add(j, "weather_detail", "Select a city to see local weather.");
        else if (weather_connection == Connection::Connected &&
                 (status == "No matching city" || status.starts_with("Multiple cities")))
            add(j, "weather_detail", status);
    }

    number(j, "last_update", last_update);
    cJSON_AddBoolToObject(j, "station_connected", online.load());
    if (home) {
        number(j, "weather_http", weather_http);
        number(j, "weather_success", provider_success);
        number(j, "weather_attempt", attempted);
        number(j, "weather_calls", weather_calls);
        number(j, "time_calls", clock_calls);
        number(j, "time_call_at", clock_call_at);
        number(j, "weather_call_at", weather_call_at);
        add(j, "weather_error", weather_error);
    }
    if (lookup_id) {
        auto* result = cJSON_AddObjectToObject(j, "city_lookup");
        number(result, "id", lookup_id);
        add(result, "status", lookup_status);
        cJSON_AddItemToObject(result, "results", parse(lookup_results).release());
    }
    cJSON_AddItemToObject(j, "clock", clock_locked());
    cJSON_AddItemToObject(j, "cities", parse(choices).release());
    if (!cached.empty())
        cJSON_AddItemToObject(j, "weather", parse(cached).release());
    auto net = esp_netif_get_handle_from_ifkey(home ? "WIFI_STA_DEF" : "WIFI_AP_DEF");
    esp_netif_ip_info_t ip{};
    char addr[20]{};
    if (net && esp_netif_get_ip_info(net, &ip) == ESP_OK) {
        esp_ip4addr_ntoa(&ip.ip, addr, sizeof(addr));
        add(j, "ip", addr);
    }
    return j;
}
const char* Command(const cJSON* j, bool) {
    const auto action = str(j, "action");
    std::unique_lock lock(mu);
    auto c = cfg;
    if (action == "time") {
        auto z = str(j, "zone");
        if (!rule(z) || !cJSON_IsBool(field(j, "automatic")) || !cJSON_IsBool(field(j, "h24")))
            return "Invalid clock settings";
        c.zone = z;
        c.automatic = flag(j, "automatic");
        c.h24 = flag(j, "h24");
    } else if (action == "sync") {
        if (!online)
            return "Connect to home Wi-Fi to synchronize";
        lock.unlock();
        manual_complete = false;
        sync(true, true);
        return nullptr;
    } else if (action == "weather" || action == "search") {
        if (!cJSON_IsString(field(j, "city")) || !cJSON_IsString(field(j, "country")) ||
            (field(j, "key") && !cJSON_IsString(field(j, "key"))) ||
            (field(j, "clear_key") && !cJSON_IsBool(field(j, "clear_key"))))
            return "Invalid weather settings";
        c.city = str(j, "city");
        c.country = str(j, "country");
        c.units = str(j, "units");
        auto key = str(j, "key");
        if (!key.empty()) {
            if (!hex(key))
                return "Expected a 32-character hexadecimal OpenWeather key";
            c.key = key;
        }
        if (flag(j, "clear_key"))
            c.key.clear();
        if (!clean(c.city, 80) ||
            (!c.country.empty() && (c.country.size() != 2 ||
                                    !std::all_of(c.country.begin(), c.country.end(),
                                                 [](char x) { return x >= 'A' && x <= 'Z'; }))) ||
            (c.units != "metric" && c.units != "imperial"))
            return "Invalid location or units";
        c.lat = num(j, "lat");
        c.lon = num(j, "lon");
        if ((field(j, "lat") || field(j, "lon")) &&
            (!cJSON_IsNumber(field(j, "lat")) || !cJSON_IsNumber(field(j, "lon")) ||
             !coord(c.lat, c.lon)))
            return "Invalid coordinates";
        if (action != "weather") {
            if (!online)
                return "Offline. Save settings and validate on home Wi-Fi.";
            if (!worker)
                return "Weather service unavailable";
            if (c.key.empty() || c.city.empty())
                return "Enter a key and city first";
            const auto id = num(j, "lookup_id");
            if (!std::isfinite(id) || id < 1 || id > 2147483647 || std::floor(id) != id)
                return "Invalid city lookup";
            lookup_id = static_cast<unsigned>(id);
            lookup_status = "Queued";
            lookup_results = "[]";
            pending = {Job::Search, c, generation, lookup_id};
            xTaskNotifyGive(worker);
            return nullptr;
        }
        if (!cJSON_IsBool(field(j, "enabled")))
            return "Invalid enable setting";
        c.enabled = flag(j, "enabled");
    } else
        return "Unknown action";
    if (!save(c))
        return "Could not save settings";
    cfg = c;
    if (action == "time") {
        apply_zone(c.zone, time(nullptr));
        lock.unlock();
        sync(online && c.automatic);
    }
    if (action == "weather") {
        ++generation;
        pending = {};
        cached.clear();
        choices = lookup_results = "[]";
        lookup_id = 0;
        next_fetch = last_update = provider_success = 0;
        weather_connection = worker ? Connection::Connecting : Connection::Failed;
        weather_error.clear();
        weather_http = 0;
        attempted = 0;
        status = !c.enabled       ? "Disabled"
                 : c.key.empty()  ? "API key required"
                 : !has_location(c) ? "City or coordinates required"
                 : online         ? "Waiting for update"
                                  : "Waiting for home Wi-Fi";
        if (worker)
            xTaskNotifyGive(worker);
    }
    return nullptr;
}
}  // namespace aura
