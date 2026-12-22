import hashlib
from pathlib import Path
import shutil
import struct
import unittest

from test_aura_transitions import build_and_run, method

ROOT = Path(__file__).resolve().parents[2]
AUDIO = ROOT / 'main/boards/anime-companion-s3/wake/timer.pcm'


class TimerAlarm(unittest.TestCase):
    def test_mono_pcm(self):
        data = AUDIO.read_bytes()
        self.assertEqual(hashlib.sha256(data).hexdigest(), "d1421d30547ee4adb7acaf1f3f370dfe67b8db004d5390a60d0fc2bf83dc1b90")
        self.assertLess(len(data), 84000)
        self.assertAlmostEqual(len(data)/48000, 1.671813, places=4)
        peak = max(abs(s) for s, in struct.iter_unpack('<h',data))
        self.assertTrue(22000 < peak < 29000)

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
struct Assets {
    static Assets& GetInstance(){static Assets instance;return instance;}
    bool CopyAssetRange(const char* name,size_t size,size_t offset,void* out,size_t n){
        assert(!strcmp(name,"timer.pcm") && size==original.size()*2 && offset+n<=size);
        memcpy(out,reinterpret_cast<char*>(original.data())+offset,n);
        return true;
    }
};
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
    std::ifstream input(R"path(PCM_PATH)path",std::ios::binary);
    original.resize(PCM_SIZE/2);
    assert(input.read(reinterpret_cast<char*>(original.data()),PCM_SIZE));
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
        build_and_run(source.replace('PCM_PATH',AUDIO.as_posix()).replace('PCM_SIZE',str(AUDIO.stat().st_size)))
