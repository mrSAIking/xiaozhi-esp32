// Call the production Music API with deterministic network, NVS and task adapters.
#include "aura_music.cc"
#include <cassert>
#include <string_view>
#include <fstream>
#include <cstdio>
#include <iterator>

static constexpr auto url = "https://github.com/example/library";
// Git tree captured at f1db216f6. No MP3 files or manifest contents required.
std::string snapshot;
std::string expected_url;
unsigned requests = 0, streams = 0;
bool limited=false, fail_tls = true, fail_stream = false, disconnect_stream = false;
const char* music::Discover(const std::string& target, std::string& bytes, const std::atomic<bool>& cancel, Listing& reply) {
    ++requests;
    assert(target == url && !cancel);
    if (limited) {reply.wait_seconds=360;return "GitHub rate limit reached";}
    if (fail_tls) return "Cannot connect to library";
    if (!snapshot.empty()) { bytes = snapshot; return nullptr; }
    bytes = R"({"truncated":false,"tree":[{"type":"blob","mode":"100644","path":"zoro.mp3"}]})";
    return nullptr;
}
const char* music::Stream(const std::string& target, AudioService&, const std::atomic<bool>& cancel, Update update, Duration duration) {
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
    assert(target.ends_with("/HEAD/zoro.mp3") && !cancel);
    ++streams;
    if (fail_stream) return "Decode failed";
    update("Playing");
    duration(281000,false);
    auto view = music::Player();
    assert(view.title=="zoro" && view.duration==281);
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
    assert(!aura::BoundedJson(std::string(13,'[')+std::string(13,']')));
    assert(!aura::BoundedJson(R"({"x":"\u0000"})"));
    assert(aura::BoundedJson(R"({"x":"[test\"{}]"})"));
    persisted = "1https://raw.githubusercontent.com/example/library/main/songs.json";
    music::Init();
    assert(music::url==url && music::enabled);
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
    mock_us += 66000000;
    music::Network(true);
    runWorker();
    check(true,"Cannot connect to library",0);
    music::Network(true);
    assert(!next_task && requests == 1);
    mock_us += 131000000;
    fail_tls = false;
    music::Network(true);
    runWorker();
    check(true,"Verified",1);
    music::Network(true);
    assert(!next_task && requests == 2);

    auto& tools = McpServer::GetInstance().tools;
    auto list = std::get<cJSON*>(tools.at("self.music.list_songs")({}));
    assert(std::string_view(music::stringField(cJSON_GetArrayItem(cJSON_GetObjectItem(list,"songs"),0),"title")) == "zoro");
    auto row = cJSON_GetArrayItem(cJSON_GetObjectItem(list,"songs"),0);
    assert(cJSON_GetObjectItem(row,"id") && !cJSON_GetObjectItem(row,"artist"));
    assert(!cJSON_GetObjectItem(row,"duration"));
    cJSON_Delete(list);
    PropertyList play;
    play.overrides.emplace("song",Property("song",0,music::songId("zoro.mp3")));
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
        assert(!next_task);
        mock_us+=66000000;
        music::Network(true);
        runWorker();
        check(true,"Verified",1);
    }
    assert(requests == 4);

    std::ifstream file("scripts/tests/music_tree_f1db216f6.json");
    assert(file);
    snapshot.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    music::Network(false);
    auto settings=cJSON_CreateObject();
    cJSON_AddStringToObject(settings,"action","music_save");
    cJSON_AddBoolToObject(settings,"enabled",true);
    cJSON_AddStringToObject(settings,"url",url);
    assert(!music::Command(settings));
    cJSON_Delete(settings);
    mock_us+=66000000;
    check(false,"Awaiting",1);  // Unchanged URL retains the first catalog offline.
    assert(!next_task);
    music::Network(true);
    runWorker();
    check(true,"Verified",23);
    int encoded=0;
    for (const auto& track:music::songs) {
        expected_url="https://raw.githubusercontent.com/example/library/HEAD/";
        for (char c : track.title) {
            if (c==' ') expected_url+="%20";
            else expected_url+=c;
        }
        expected_url+=".mp3";
        encoded+=expected_url.find("%20")!=std::string::npos;
        for (const auto& request:{track.title,track.id}) {
            play.overrides.at("song").data=request;
            assert(std::get<bool>(tools.at("self.music.play")(play)));
            runWorker();
            assert(!music::active && !music::speaker_claimed);
            app.scheduled();
        }
    }
    assert(encoded==8);
    PropertyList query;
    query.overrides.emplace("query",Property("query",0,std::string("Zoro")));
    list=std::get<cJSON*>(tools.at("self.music.list_songs")(query));
    assert(cJSON_GetNumberValue(cJSON_GetObjectItem(list,"total"))==1);
    cJSON_Delete(list);
    expected_url="https://raw.githubusercontent.com/example/library/HEAD/zoro.mp3";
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
    mock_us+=66000000;
    music::Network(true);
    runWorker();
    check(true,"Verified",23);
    assert(std::get<bool>(tools.at("self.music.play")(play)));
    runWorker();
    app.scheduled();
    assert(app.listens==49);
    // A same-source refresh failure must preserve the verified catalog.
    snapshot=R"({"tree":[],"truncated":true})";
    mock_us+=901000000;
    music::Network(true);
    runWorker();
    check(true,"Incomplete",23);
    snapshot=R"({"tree":[)";
    mock_us+=66000000;
    music::Network(true);
    runWorker();
    check(true,"Incomplete",23);
    mock_us+=131000000;
    std::ifstream restored("scripts/tests/music_tree_f1db216f6.json");
    snapshot.assign(std::istreambuf_iterator<char>(restored),std::istreambuf_iterator<char>());
    music::Network(true);
    runWorker();
    check(true,"Verified",23);
    const auto before=requests;
    assert(!music::configure(true,url) && !next_task);
    check(true,"Verified",23);
    fail_tls=true;
    mock_us+=66000000;
    music::Network(false);
    music::Network(true);
    music::Network(true);
    runWorker();
    check(true,"Cannot connect to library",23);
    assert(requests==before+1);
    music::Network(true);
    assert(!next_task);
    fail_tls=false;
    mock_us+=66000000;
    music::Network(true);
    runWorker();
    check(true,"Verified",23);
    music::Network(false);
    assert(!music::configure(true,"https://github.com/example/music"));
    check(false,"Awaiting",0);
    assert(!next_task);
    assert(!music::configure(true,url));
    mock_us+=66000000;
    music::Network(true);
    runWorker();
    check(true,"Verified",23);
    app.audio.stalled=true;
    assert(std::get<bool>(tools.at("self.music.play")(play)));
    runWorker();
    app.scheduled();
    assert(app.listens==49 && music::Player().state=="Error" && !music::speaker_claimed);
    app.audio.stalled=false;
    const auto initial=requests;
    mock_us+=899000000;
    music::Network(true);
    assert(!next_task);
    assert(std::get<bool>(tools.at("self.music.play")(play)));
    mock_us+=2000000;
    music::Network(true);
    assert(requests==initial);
    snapshot=R"({"truncated":false,"tree":[{"type":"blob","mode":"100644","path":"New.MP3"}]})";
    runWorker();
    assert(requests==initial+1 && music::songs.size()==1 && music::songs.front().title=="New");
    limited=true;
    mock_us+=901000000;
    music::Network(true);
    runWorker();
    check(true,"GitHub rate limit",1);
    music::Network(false);
    mock_us+=300000000;
    music::Network(true);
    assert(!next_task);
    mock_us+=61000000;
    limited=false;
    snapshot=R"({"tree":[],"truncated":false})";
    music::Network(true);
    runWorker();
    check(true,"Verified",0);
    music::Network(false);
    const std::string folder="https://github.com/some-owner/music.repo/tree/live%2F2026/songs";
    assert(!music::configure(true,folder) && persisted=="1"+folder);
    assert(music::configure(true,"https://github.com/a/b/tree/../songs") && persisted=="1"+folder);
    std::puts("Verified 23 tracks by title and ID, legacy migration, interrupted stream, scheduled additions and deletion");

}
