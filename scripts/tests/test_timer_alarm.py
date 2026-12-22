from pathlib import Path
import shutil
import unittest

from test_aura_transitions import build_and_run, method

ROOT = Path(__file__).resolve().parents[2]
AUDIO = ROOT / 'main/boards/anime-companion-s3/wake/timer.pcm'


class TimerAlarm(unittest.TestCase):
    def test_mono_pcm(self):
        self.assertFalse(AUDIO.exists())
        self.assertNotIn("timer.pcm", (ROOT / "scripts/pack_anime_assets.py").read_text())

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
#define ESP_ERROR_CHECK(x) assert((x)==0)
std::vector<int32_t> speaker;
int i2s_channel_write(int,const int32_t* data,size_t bytes,size_t* written,int){
    speaker.insert(speaker.end(),data,data+bytes/sizeof(int32_t));
    *written=bytes;
    return 0;
}
namespace aura_ref {void Commit(const int32_t*,size_t,int){}}
struct NoAudioCodec {
    std::mutex data_if_mutex_;
    int output_sample_rate_=24000, previous_gain_=0, tx_handle_=0, volume=0;
    int output_volume(){return volume;}
    int Write(const int16_t*,int);
};
""" + method("main/audio/codecs/no_audio_codec.cc","int NoAudioCodec::Write(") + r"""
#define TAG "audio"
#define ESP_LOGW(...)
std::vector<int16_t> original,played;
std::atomic<uint32_t> timer_chime_generation_{1};
#include "alarm_synth.h"
struct Codec : NoAudioCodec {
    bool interrupt=false;
    int output_sample_rate(){return 24000;}
    void OutputSamples(const int16_t* data,int count){
        assert(count>0 && count<=240);
        assert(Write(data,count)==count);
        played.insert(played.end(),data,data+count);
        if(interrupt) ++timer_chime_generation_;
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
    codec.interrupt=true;
    service.OutputTimerChime(1);
    assert(played.size()==240);
    played.clear();
    service.OutputTimerChime(1);
    assert(played.empty());
}
"""
        build_and_run(source)
