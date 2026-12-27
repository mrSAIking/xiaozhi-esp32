// Call the production Music API with deterministic network, NVS and task adapters.
#include "aura_music.cc"
#include <cassert>
#include <string_view>
#include <fstream>
#include <cstdio>
#include <iterator>

static constexpr const char* url = "https://raw.githubusercontent.com/mrSAIking/aura-music/main/songs.json";
// Manifest snapshot from aura-music f1db216f6. Exercise the real parser and MCP callbacks.
std::string snapshot;
std::string expected_url;
unsigned requests = 0, streams = 0;
bool fail_tls = true, fail_stream = false, disconnect_stream = false;
const char* music::Manifest(const std::string& target, std::string& bytes, const std::atomic<bool>& cancel) {
    ++requests;
    assert(target == url && !cancel);
    if (fail_tls) return "Cannot connect to library";
    if (!snapshot.empty()) { bytes = snapshot; return nullptr; }
    bytes = R"({"version":1,"songs":[{"id":"001","title":"Zoro","artist":"Unknown","duration_seconds":281,"file":"zoro.mp3"}]})";
    return nullptr;
}
const char* music::Stream(const std::string& target, AudioService&, const std::atomic<bool>& cancel, Update update) {
    if (!snapshot.empty()) {
        assert(target == expected_url && !cancel);
        ++streams;
        update("Playing");
        if (disconnect_stream) {
            music::Network(false);
            assert(cancel && !music::speaker_claimed);
            return "Stream interrupted";
        }
        return nullptr;
    }
    assert(target.ends_with("/main/zoro.mp3") && !cancel);
    ++streams;
    if (fail_stream) return "Decode failed";
    update("Playing");
    auto view = music::Player();
    assert(view.title=="Zoro" && view.artist=="Unknown" && view.duration==281);
    assert(view.state=="Playing" && view.id==music::PlaybackId());
    return nullptr;
}

static void runWorker() {
    assert(next_task);
    auto task = std::exchange(next_task, nullptr);
    task(nullptr);
}
static void check(bool ready, std::string_view label, int count) {
    auto s = music::Status();
    assert(cJSON_IsTrue(cJSON_GetObjectItem(s,"station_ready")) == ready);
    assert(cJSON_IsTrue(cJSON_GetObjectItem(s,"verified")) == (ready && label == "Verified"));
    assert(std::string_view(music::stringField(s,"library")).find(label) != std::string_view::npos);
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(s,"count")) == count);
    cJSON_Delete(s);
}
int main() {
    persisted = std::string("1") + url;
    music::Init();
    assert(McpServer::GetInstance().tools.size() == 4);
    music::Network(false);
    check(false,"Awaiting",0);
    assert(!next_task && !requests);

    // A low-memory window during activation should not strand the library.
    fail_allocation = true;
    music::Network(true);
    check(true,"allocation failed",0);
    assert(!next_task);
    fail_allocation = false;
    mock_us += 6000000;
    music::Network(true);
    runWorker();
    check(true,"Cannot connect to library",0);
    music::Network(true);
    assert(!next_task && requests == 1);
    mock_us += 16000000;
    fail_tls = false;
    music::Network(true);
    runWorker();
    check(true,"Verified",1);
    music::Network(true);
    assert(!next_task && requests == 2);

    auto& tools = McpServer::GetInstance().tools;
    auto list = std::get<cJSON*>(tools.at("self.music.list_songs")({}));
    assert(std::string_view(music::stringField(cJSON_GetArrayItem(cJSON_GetObjectItem(list,"songs"),0),"title")) == "Zoro");
    auto row = cJSON_GetArrayItem(cJSON_GetObjectItem(list,"songs"),0);
    assert(cJSON_GetObjectItem(row,"id") && !cJSON_GetObjectItem(row,"artist"));
    assert(!cJSON_GetObjectItem(row,"duration"));
    cJSON_Delete(list);
    PropertyList play;
    play.overrides.emplace("song",Property("song",0,std::string("001")));
    assert(std::get<bool>(tools.at("self.music.play")(play)));
    runWorker();
    assert(streams == 1 && !music::active && !music::speaker_claimed);
    assert(music::Player().state=="Completed");
    auto status=std::get<cJSON*>(tools.at("self.music.status")({}));
    assert(!cJSON_GetObjectItem(status,"artist"));
    cJSON_Delete(status);
    auto& app=Application::GetInstance();
    assert(app.audio.drains==3);
    auto completed=app.scheduled;
    completed();
    completed();
    assert(app.listens==1);
    assert(std::get<bool>(tools.at("self.music.play")(play)));
    runWorker();
    auto stale=app.scheduled;
    fail_stream=true;
    assert(std::get<bool>(tools.at("self.music.play")(play)));
    stale();
    runWorker();
    app.scheduled();
    assert(app.listens==1);
    fail_stream=false;
    for(int i=0;i<5;++i) {
        assert(std::get<bool>(tools.at("self.music.play")(play)));
        unsigned id=music::PlaybackId();
        assert(id && music::Stop() && !music::active);
        assert(!music::StopPlayback(id));
        runWorker();
        app.scheduled();
        assert(!music::speaker_claimed && app.listens==1);
    }

    for(int cycle=0; cycle<2; ++cycle) {
        music::Network(false);
        check(false,"Awaiting",1);
        music::Network(true);
        runWorker();
        check(true,"Verified",1);
    }
    assert(requests == 4);

    std::ifstream file("scripts/tests/music_catalog_f1db216f6.json");
    assert(file);
    snapshot.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    music::Network(false);
    auto settings=cJSON_CreateObject();
    cJSON_AddStringToObject(settings,"action","music_save");
    cJSON_AddBoolToObject(settings,"enabled",true);
    cJSON_AddStringToObject(settings,"url",url);
    assert(!music::Command(settings));
    cJSON_Delete(settings);
    check(false,"Awaiting",1);  // Unchanged URL retains the first catalog offline.
    assert(!next_task);
    music::Network(true);
    runWorker();
    check(true,"Verified",23);
    auto manifest = cJSON_Parse(snapshot.c_str());
    assert(manifest);
    auto rows = cJSON_GetObjectItem(manifest,"songs");
    int encoded = 0;
    for (int i=0; i<23; ++i) {
        auto entry = cJSON_GetArrayItem(rows,i);
        std::string path = music::stringField(entry,"file");
        encoded += path.find(' ') != path.npos;
        expected_url = std::string(url, std::string(url).rfind('/')+1);
        for (char c : path) {
            if (c==' ') expected_url+="%20";
            else expected_url+=c;
        }
        for (const char* field : {"title","id"}) {
            std::string request=music::stringField(entry,field);
            play.overrides.at("song").data=request;
            assert(std::get<bool>(tools.at("self.music.play")(play)));
            runWorker();
            assert(!music::active && !music::speaker_claimed);
            app.scheduled();
        }
    }
    cJSON_Delete(manifest);
    assert(encoded==8);
    PropertyList query;
    query.overrides.emplace("query",Property("query",0,std::string("Zoro")));
    list=std::get<cJSON*>(tools.at("self.music.list_songs")(query));
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(list,"total"))==1);
    cJSON_Delete(list);
    expected_url="https://raw.githubusercontent.com/mrSAIking/aura-music/main/zoro.mp3";
    play.overrides.at("song").data=std::string("Zoro");
    assert(std::get<bool>(tools.at("self.music.play")(play)));
    runWorker();
    app.scheduled();
    assert(app.listens==48);
    disconnect_stream=true;
    assert(std::get<bool>(tools.at("self.music.play")(play)));
    runWorker();
    app.scheduled();
    assert(app.listens==48 && !music::active && !music::speaker_claimed);
    check(false,"Awaiting",23);
    disconnect_stream=false;
    music::Network(true);
    runWorker();
    check(true,"Verified",23);
    assert(std::get<bool>(tools.at("self.music.play")(play)));
    runWorker();
    app.scheduled();
    assert(app.listens==49);
    // A same-source refresh failure must preserve the verified catalog.
    const auto before=requests;
    assert(!music::configure(true,url) && !next_task);
    check(true,"Verified",23);
    fail_tls=true;
    music::Network(false);
    music::Network(true);
    music::Network(true);
    runWorker();
    check(true,"Cannot connect to library",23);
    assert(requests==before+1);
    music::Network(true);
    assert(!next_task);
    fail_tls=false;
    mock_us+=6000000;
    music::Network(true);
    runWorker();
    check(true,"Verified",23);
    music::Network(false);
    assert(!music::configure(true,"https://raw.githubusercontent.com/example/music/main/list.json"));
    check(false,"Awaiting",0);
    assert(!next_task);
    assert(!music::configure(true,url));
    music::Network(true);
    runWorker();
    check(true,"Verified",23);
    std::puts("Verified 23 tracks by title and ID, Zoro stem, interrupted stream and reconnection");
}
