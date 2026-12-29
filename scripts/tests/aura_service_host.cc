// Host integration checks exercise the firmware service against deterministic IDF adapters.
#include <cassert>
#include <iostream>
#include <thread>
#include <tuple>
#include "aura_search.h"
#include "music_catalog.h"
#include "aura_service.cc"
using namespace aura;
int main() {
    const std::string base="https://github.com/example/library";
    std::vector<music::Song> tracks;
    auto testCatalog=[&](const char* file){auto j=parse(std::string(R"({"truncated":false,"tree":[{"type":"blob","mode":"100644","path":")")+file+R"("}]})");return music::catalog(base,j.get(),tracks);};
    assert(testCatalog("songs/test.mp3") && tracks.front().url=="https://raw.githubusercontent.com/example/library/HEAD/songs/test.mp3");
    assert(testCatalog("songs/a b%20c.MP3") && tracks.front().url.ends_with("/songs/a%20b%2520c.MP3"));
    assert(testCatalog("曲/a b?#.MP3") && tracks.front().url.ends_with("/%E6%9B%B2/a%20b%3F%23.MP3"));
    {
        auto paths=parse(R"({"truncated":false,"tree":[{"type":"blob","mode":"100644","path":"My 曲/a +#.mp3"},{"type":"blob","mode":"100644","path":"My 曲2/out.mp3"}]})");
        assert(music::catalog("https://github.com/different-owner/Audio_2/tree/release%2Fx/My%20曲",paths.get(),tracks));
        assert(tracks.size()==1 && tracks[0].title=="a +#" &&
               tracks[0].url=="https://raw.githubusercontent.com/different-owner/Audio_2/release/x/My%20%E6%9B%B2/a%20%2B%23.mp3");
        for(auto bad:{"/tree/a/%2e%2e","/tree/x/y%00","/tree/a//x","/tree/%zz","/tree/x?secret=y"})
            assert(music::repository(base+bad).empty());
    }
    assert(music::normalize("CAFÉ")=="café");
    assert(music::normalize("Aasa_Kooda.MP3")=="aasa kooda");
    assert(!testCatalog("../A.mp3") && !testCatalog("a//b.mp3"));
    assert(!music::catalog(base,nullptr,tracks));
    auto malformed=parse(R"({"truncated":false,"tree":[{"type":"bad","mode":"100644","path":"missing.mp3"}]})");
    assert(!music::catalog(base,malformed.get(),tracks) && tracks.size()==1);
    auto truncated=parse(R"({"truncated":true,"tree":[]})");
    assert(!music::catalog(base,truncated.get(),tracks) && tracks.size()==1);
    for(auto bad : {"http://github.com/a/b","https://github.com.evil/a/b",
        "https://github.com/a/b?query","https://github.com/a/..","https://github.com/a/b/c"})
        assert(music::repository(bad).empty());
    for(int n=1;n<15;n++)tracks.push_back({std::to_string(n),"Song "+std::to_string(n),""});
    for(int offset:{0,6,12}){
        Json page(music::page(tracks,"",offset,6),cJSON_Delete);
        assert(num(page.get(),"total")==15);
        assert(cJSON_GetArraySize(field(page.get(),"songs"))==(offset==12?3:6));
        assert((field(page.get(),"next_offset")!=nullptr)==(offset<12));
    }
    Json filtered(music::page(tracks,"song 14",0,6),cJSON_Delete);
    assert(num(filtered.get(),"total")==1);
    Init();
    auto cmd = [](std::string raw, bool home = false) {
        auto j = parse(raw);
        return Command(j.get(), home);
    };
    const std::string key(32, 'a'), token(32, 'e');
    assert(cmd(R"({"action":"time","zone":"Mars","h24":true,"automatic":true})"));
    assert(cmd(R"({"action":"sync"})"));
    assert(cmd(R"({"action":"pair"})",true));
    assert(
        !cmd("{\"action\":\"weather\",\"enabled\":true,\"units\":\"metric\",\"country\":\"IN\","
             "\"city\":\"A & B\",\"key\":\"" +
             key + "\"}"));
    auto snap = []() {
        Json s(Snapshot(false), cJSON_Delete);
        return serialize(s.get());
    };
    auto weather_status = [&] { return str(parse(snap()).get(), "weather_status"); };
    assert(weather_status() == "Awaiting Wi-Fi");
    assert(snap().find(key) == std::string::npos && snap().find(token) == std::string::npos);
    Json legacy = parse(strings["config"]);
    add(legacy.get(), "verifier", token);
    strings["config"] = serialize(legacy.get());
    cfg = {};
    load();
    assert(cfg.city == "A & B" && cfg.key == key);
    assert(strings["config"].find("verifier") == std::string::npos);
    {
        Json t(Clock(), cJSON_Delete);
        assert(!flag(t.get(), "synchronized"));
        calendar::DateTime local;
        assert(ReadCalendarTime(local) && !local.Valid());
    }
    Online(true);
    assert(weather_status() == "Connecting");
    geocode = R"([{"name":"A & B","country":"IN","lat":12,"lon":76}])";
    observation =
        R"({"name":"A","sys":{"country":"IN","sunrise":100,"sunset":200},"main":{"temp":25,"feels_like":26,"temp_min":24,"temp_max":27,"humidity":80},"weather":[{"description":"clouds"}],"wind":{"speed":4},"dt":1700000000})";
    process_weather();
    assert(calls == 2 && urls[0].find("A%20%26%20B%2CIN") != std::string::npos);
    Json w(Weather(), cJSON_Delete);
    assert(num(w.get(), "humidity") == 80 && str(w.get(), "temperature_unit") == "C");
    assert(weather_status() == "Connected");
    Online(false);
    Json offline(Weather(), cJSON_Delete);
    assert(!field(offline.get(), "temp") && str(offline.get(), "status") == "Offline");
    Online(true);
    process_weather();
    assert(calls == 4);
    mock_us += 721000000;
    reply_code = 401;
    process_weather();
    assert(status.starts_with("OpenWeather HTTP 401") && cached.empty());
    assert(weather_status() == "Invalid API key");
    reply_code = 429;
    mock_us += 91000000;
    process_weather();
    assert(status == "OpenWeather rate limit");
    assert(weather_status() == "Connection failed");
    reply_code = 200;
    geocode = "[]";
    mock_us += 91000000;
    process_weather();
    assert(status == "No matching city");
    geocode = R"([{"name":"A","lat":10,"lon":20},{"name":"A","lat":11,"lon":20}])";
    mock_us += 91000000;
    process_weather();
    assert(status.starts_with("Multiple cities") && cached.empty());
    reply_code = 0;
    mock_us += 91000000;
    process_weather();
    assert(status == "Internet or TLS connection unavailable" && IsOnline());
    reply_code = 200;
    assert(!cmd(R"({"action":"time","zone":"America/New_York","h24":true,"automatic":false})"));
    for (auto [stamp, offset] :
         {std::pair<time_t, const char*>{1704067200, "-0500"}, {1719792000, "-0400"}}) {
        tm t{};
        localtime_r(&stamp, &t);
        char buf[16];
        strftime(buf, sizeof(buf), "%z", &t);
        assert(std::string(buf) == offset);
    }
    for (auto [name, stamp, offset] : {
             std::tuple<const char*, time_t, const char*>{"Asia/Kolkata", 1704067200, "+0530"},
             {"Asia/Kathmandu", 1719792000, "+0545"},
             {"America/St_Johns", 1704067200, "-0330"},
             {"Australia/Sydney", 1704067200, "+1100"},
             {"Australia/Sydney", 1719792000, "+1000"},
             {"Europe/London", 1719792000, "+0100"}}) {
        assert(!cmd(std::string(R"({"action":"time","h24":true,"automatic":false,"zone":")") +
                    name + "\"}"));
        tm local{};
        localtime_r(&stamp, &local);
        char value[16]{};
        strftime(value, sizeof(value), "%z", &local);
        assert(std::string(value) == offset);
    }
    // The 2026 Gaza DST transition predates the final recurring rule.
    for (auto [stamp, expected] : {std::pair<time_t, int>{1774180800, 14}, {1776600000, 15}}) {
        apply_zone("Asia/Gaza", stamp);
        tm local{};
        localtime_r(&stamp, &local);
        assert(local.tm_hour == expected);
    }
    apply_zone(cfg.zone, time(nullptr));
    assert(!ntp_running);
    assert(!cmd(R"({"action":"sync"})"));
    assert(ntp_running);
    timeval tv{1700000000, 0};
    sync_callback(&tv);
    Json clock(Clock(), cJSON_Delete);
    assert(flag(clock.get(), "synchronized"));
    {
        const bool connected = online.exchange(false);
        const auto prior_zone = cfg.zone;
        auto verify_clock = [](const char* zone, int offset) {
            cfg.zone = zone;
            calendar::DateTime date;
            const time_t before = time(nullptr) + offset;
            assert(ReadCalendarTime(date) && date.Valid());
            const time_t after = time(nullptr) + offset;
            bool matches = false;
            for (auto epoch : {before, after}) {
                tm expected{};
                gmtime_r(&epoch, &expected);
                matches |= date.hour == expected.tm_hour && date.minute == expected.tm_min &&
                           date.year == expected.tm_year + 1900 && date.month == expected.tm_mon + 1 &&
                           date.day == expected.tm_mday && date.weekday == expected.tm_wday;
            }
            assert(matches);
        };
        verify_clock("Etc/UTC", 0);
        verify_clock("Asia/Kathmandu", 345 * 60);
        cfg.zone = prior_zone;
        online.store(connected);
    }
    assert(!cmd(
        R"({"action":"weather","enabled":false,"clear_key":true,"city":"","country":"","units":"imperial"})"));
    assert(cfg.key.empty());
    const std::string draft(32, 'b');
    const auto request_city = [&](int id) {
        return cmd(R"({"action":"search","city":"London","country":"GB","units":"metric","lookup_id":)" +
                   std::to_string(id) + R"(,"key":")" + draft + "\"}");
    };
    assert(!request_city(42));
    geocode = R"([{"name":"London","country":"GB","lat":51.5,"lon":-0.12},{"name":"Bad","lon":0}])";
    process_weather();
    auto result = parse(snap());
    const auto lookup = field(result.get(), "city_lookup");
    assert(num(lookup, "id") == 42 && cJSON_GetArraySize(field(lookup, "results")) == 1);
    assert(cfg.key.empty() && snap().find(draft) == std::string::npos);
    assert(urls.back().find("London%2CGB") != std::string::npos);
    assert(!request_city(43));
    geocode = "[]";
    pause_http = true;
    std::thread old_lookup(process_weather);
    http_entered.acquire();
    assert(!request_city(44));
    http_resume.release();
    old_lookup.join();
    result = parse(snap());
    assert(num(field(result.get(), "city_lookup"), "id") == 44);
    assert(str(field(result.get(), "city_lookup"), "status") == "Queued");
    process_weather();
    result = parse(snap());
    assert(cJSON_GetArraySize(field(field(result.get(), "city_lookup"), "results")) == 0);
    assert(cmd(R"({"action":"weather","enabled":true,"city":"","country":"","lat":51.5,"units":"metric"})"));
    assert(!cmd(R"({"action":"weather","enabled":true,"city":"","country":"","lat":51.5,"lon":-0.12,"units":"metric"})"));
    assert(coord(cfg.lat, cfg.lon));
    // Leave HTTPS blocked, then change configuration on another task. The client
    // must remain responsive and the old HTTP response must never enter the cache.
    assert(
        !cmd("{\"action\":\"weather\",\"enabled\":true,\"city\":\"Test\",\"country\":\"IN\","
             "\"lat\":10,\"lon\":70,\"units\":\"metric\",\"key\":\"" +
             key + "\"}"));
    pause_http = true;
    std::thread request(process_weather);
    http_entered.acquire();
    assert(!snap().empty());
    assert(!cmd(R"({"action":"weather","enabled":false,"city":"","country":"","units":"metric"})"));
    http_resume.release();
    request.join();
    assert(cached.empty() && !cfg.enabled);
    // Validate a saved weather key before any city is configured without publishing test observations.
    assert(!cmd("{\"action\":\"weather\",\"enabled\":true,\"units\":\"metric\",\"country\":\"\",\"city\":\"\",\"key\":\"" + key + "\"}"));
    assert(weather_status() == "Connecting");
    process_weather();
    assert(weather_status() == "Connected" && cached.empty() && cfg.city.empty());
    auto previous_calls = calls;
    process_weather();
    assert(calls == previous_calls);
    assert(!cmd(R"({"action":"weather","enabled":true,"city":"","country":"","units":"imperial","key":""})"));
    assert(cfg.key == key);
    assert(!cmd(R"({"action":"weather","enabled":true,"city":"","country":"","units":"metric","clear_key":true})"));
    assert(weather_status() == "API key required");

    assert(!SearchAvailable() && !Search("fixture", true));
    auto search_status = [] {
        Json state(cJSON_CreateObject(), cJSON_Delete);
        SearchSnapshot(state.get(), false);
        return str(field(state.get(), "tavily"), "status");
    };
    auto save_search = [](const char* body) {
        auto j = parse(body);
        return SearchCommand(j.get(), false);
    };
    assert(search_status() == "API key required");
    assert(!ConfigureSearch("test-key-one", 1));
    assert(SearchAvailable());
    Online(false);
    int before = calls;
    assert(!Search("fixture", true) && calls == before);
    assert(search_status() == "Awaiting Wi-Fi");
    ValidateSearchConnection();
    assert(calls == before);
    Online(true);
    assert(search_status() == "Connecting");
    observation = R"({"key":{"usage":0},"account":{"plan_limit":1000}})";
    ValidateSearchConnection();
    assert(search_status() == "Connected" && urls.back() == "https://api.tavily.com/usage");
    assert(auth == "Bearer test-key-one");
    before = calls;
    ValidateSearchConnection();
    assert(calls == before);
    assert(!save_search(R"({"action":"tavily","enabled":true,"key":""})"));
    ValidateSearchConnection();
    assert(auth == "Bearer test-key-one" && search_status() == "Connected");
    observation = R"({"results":[],"answer":"Test observation"})";
    assert(Search("fixture", true) && auth == "Bearer test-key-one");
    assert(urls.back() == "https://api.tavily.com/search");
    assert(!ConfigureSearch("test-key-two", 1));
    reply_code = 401;
    ValidateSearchConnection();
    assert(search_status() == "Invalid API key" && auth == "Bearer test-key-two");
    assert(Search("fixture", true).error() == "Invalid Tavily key" &&
           auth == "Bearer test-key-two");
    reply_code = 429;
    assert(Search("fixture", true).error() == "Tavily rate limit");
    reply_code = 0;
    assert(!Search("fixture", true));
    assert(search_status() == "Connection failed");
    before = calls;
    ValidateSearchConnection();
    assert(calls == before);
    mock_us += 91000000;
    reply_code = 200;
    observation = R"({"key":{"usage":0},"account":{}})";
    ValidateSearchConnection();
    assert(search_status() == "Connected" && calls == before + 1);
    Online(false);
    assert(search_status() == "Awaiting Wi-Fi");
    Online(true);
    ValidateSearchConnection();
    assert(search_status() == "Connected" && calls == before + 2);
    before = calls;
    assert(!ConfigureSearch(nullptr, 0) && !SearchAvailable() && !Search("fixture", true));
    assert(search_status() == "Disabled");
    assert(!save_search(R"({"action":"tavily","enabled":true,"clear_key":true})") && !SearchAvailable() && !Search("fixture", true) &&
           calls == before);
    Json searchState(cJSON_CreateObject(), cJSON_Delete);
    SearchSnapshot(searchState.get(), true);
    assert(serialize(searchState.get()).find("test-key") == std::string::npos);
    std::cout << "Service persistence, masking, pairing, geocoding, cache, failures, SNTP and DST "
                 "passed.\n";
}
