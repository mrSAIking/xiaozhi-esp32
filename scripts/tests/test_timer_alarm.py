from pathlib import Path
import shutil
import unittest

from test_aura_transitions import build_and_run, method

ROOT = Path(__file__).resolve().parents[2]
AUDIO = ROOT / 'main/boards/anime-companion-s3/wake/timer.pcm'


class TimerAlarm(unittest.TestCase):
    def test_completion_wiring(self):
        # The mixer notifies queue drain before DMA retirement. Both the
        # application event and subsequent display snapshots must observe it.
        board = "main/boards/anime-companion-s3/aura_timer.cc"
        for signature in ("Snapshot Status()", "void PollAlarm("):
            self.assertIn("FinishDrainedAlarm(", method(board, signature))
        output = method("main/audio/audio_service.cc", "void AudioService::AudioOutputTask()")
        self.assertLess(output.index("OutputTimerChime("), output.index("DrainDeadlineUs()"))
        self.assertLess(output.index("DrainDeadlineUs()"), output.index("MarkPlaybackDrainedLocked()"))

    def test_mono_pcm(self):
        self.assertFalse(AUDIO.exists())
        self.assertNotIn("timer.pcm", (ROOT / "scripts/pack_anime_assets.py").read_text())

    @unittest.skipUnless(shutil.which("c++") or shutil.which("cl"), "host C++ required")
    def test_return_after_final_dma_descriptor(self):
        board = "main/boards/anime-companion-s3/"
        source = r"""
#include "timer_model.h"
#include <cassert>
#include <mutex>
#include <atomic>
using namespace aura::timer;
int64_t now=0;
int64_t esp_timer_get_time(){return now;}
namespace aura_ref {
constexpr int rate=24000;
constexpr int AUDIO_CODEC_DMA_FRAME_NUM=240;
int64_t end_frame=0;
std::mutex mutex;
""" + method(board+"aura_reference.cc","int64_t DrainDeadlineUs()") + r"""
}
struct AudioService {
    std::mutex audio_queue_mutex_;
    std::atomic<uint32_t> timer_chime_generation_{1};
    int64_t timer_chime_end_us_=0;
    bool idle=true, drained=true;
    int queues=0;
    bool TimerChimeDrained(uint32_t);
    bool IsPlaybackIdle(){return idle;}
    bool SpeakerDrained(){return drained;}
    void StopTimerChime(){++timer_chime_generation_;}
    uint32_t QueueTimerChime(){
        ++queues;idle=drained=false;timer_chime_end_us_=0;
        return ++timer_chime_generation_;
    }
} audio;
AudioService& Audio(){return audio;}
std::mutex mutex;
Controller timer;
""" + method("main/audio/audio_service.cc","bool AudioService::TimerChimeDrained(")
        for signature in ("static void FinishDrainedAlarm(", "Snapshot Status()", "void PollAlarm("):
            source += "\n" + method(board+"aura_timer.cc", signature)
        source += r"""
int main(){
    assert(timer.SetView(View::Calendar,0) && timer.Start(60,0));
    now=60*kSecond;
    PollAlarm(true);
    assert(audio.queues==1 && Status().remaining==0);
    // Queued but still pending, even if the nominal five seconds have elapsed.
    now+=5100000;
    PollAlarm(true);
    assert(Visible(Status(),true,true)==View::Timer);
    audio.idle=true;
    aura_ref::end_frame=now*24000/1000000+480;
    audio.timer_chime_end_us_=aura_ref::DrainDeadlineUs();
    PollAlarm(true); // Queue event, with 30 ms of speaker tail still left.
    now+=29999;
    assert(Status().state==Phase::Completed);
    // No second drain callback. Unrelated audio must not extend the alarm.
    audio.idle=false;
    aura_ref::end_frame+=24000;
    ++now;
    assert(Status().state==Phase::Inactive && Status().view==View::Ai);
    PollAlarm(true);
    assert(audio.queues==1 && timer.AlarmToken()==0);
}
"""
        build_and_run(source)

    @unittest.skipUnless(shutil.which("c++") or shutil.which("cl"), "host C++ required")
    def test_output_task(self):
        source = r"""
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>
#include <cmath>
#include <mutex>
#define CONFIG_BOARD_TYPE_ANIME_COMPANION_S3 1
#define AUDIO_CODEC_DMA_FRAME_NUM 120
#define portMAX_DELAY 0
#define ESP_OK 0
bool fail_write=false;
#define ESP_ERROR_CHECK(x) assert((x)==0)
std::vector<int32_t> speaker;
int i2s_channel_write(int,const int32_t* data,size_t bytes,size_t* written,int timeout){
    assert(timeout==200);
    if(fail_write){*written=0;return -1;}
    speaker.insert(speaker.end(),data,data+bytes/sizeof(int32_t));
    *written=bytes;
    return 0;
}
namespace aura_ref {void Commit(const int32_t*,size_t,int){}}
struct NoAudioCodec {
    std::mutex data_if_mutex_;
    int output_sample_rate_=24000, previous_gain_=0, tx_handle_=0, volume=0;
    int output_volume(){return volume;}
    int WritePcm(const int16_t*,int,bool);
};
#if CONFIG_BOARD_TYPE_ANIME_COMPANION_S3
""" + method("main/audio/codecs/no_audio_codec.cc","int NoAudioCodec::WritePcm(") + r"""
#define TAG "audio"
#define ESP_LOGW(...)
std::vector<int16_t> original,played;
std::atomic<uint32_t> timer_chime_generation_{1};
#include "alarm_synth.h"
struct Codec : NoAudioCodec {
    bool interrupt=false;
    int output_sample_rate(){return 24000;}
    int OutputSamples(const int16_t* data,int count){
        assert(count>0 && count<=240);
        if(WritePcm(data,count,true)!=count) return 0;
        played.insert(played.end(),data,data+count);
        if(interrupt) ++timer_chime_generation_;
        return count;
    }
} codec;
struct AudioService {
    Codec* codec_=&codec;
    void OutputTimerChime(uint32_t);
};
""" + method("main/audio/audio_service.cc","void AudioService::OutputTimerChime(") + r"""
int main(){
    original.resize(120000);
    for (unsigned i=0;i<original.size();++i)
        original[i]=aura::AlarmSample(i);
    assert(original.front()==0 && original.back()==0);
    for (int i=1;i<120000;++i) assert(std::abs(original[i]-original[i-1])<16500);
    assert(*std::max_element(original.begin(),original.end())>22000);
    for(int v:original) assert(std::abs(v)<30000);
    AudioService service;
    for (int level:{0,50,100}){
        played.clear();
        speaker.clear();
        codec.volume=level;
        codec.previous_gain_=level*level*65536/10000;
        service.OutputTimerChime(1);
        assert(original==played && speaker.size()==original.size());
        for(size_t i=0;i<speaker.size();++i)
            assert(speaker[i]==int64_t(original[i])*level*level*65536/10000);
    }
    played.clear();
    fail_write=true;
    service.OutputTimerChime(1);
    assert(played.empty());
    fail_write=false;
    codec.interrupt=true;
    service.OutputTimerChime(1);
    assert(played.size()==240);
    played.clear();
    service.OutputTimerChime(1);
    assert(played.empty());
}
"""
        build_and_run(source)
