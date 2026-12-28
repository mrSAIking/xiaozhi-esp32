// Desktop driver for the same compositing, mesh, sampler and dirty regions used on the board.
#include <array>
#include <chrono>
#include "purple_compositor.h"
#include "lcd_strips.h"
#include <cassert>
#include <filesystem>
#include "purple_baseline_pose.h"
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include "aura_ui.h"
#include "alarm_synth.h"
using namespace avatar;

std::vector<uint16_t> Read(const std::string& path, int pixels) {
    std::vector<uint16_t> data(pixels);
    std::ifstream stream(path, std::ios::binary);
    if (!stream.read(reinterpret_cast<char*>(data.data()), 2 * pixels))
        throw std::runtime_error("Cannot read " + path);
    return data;
}
int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--alarm") {
        std::ofstream out(argv[2],std::ios::binary);
        aura::AlarmBlock pcm;
        for (unsigned i = 0; i < aura::kAlarmBlocks; ++i) {
            aura::RenderAlarmBlock(i, pcm);
            for (uint16_t v : pcm) {
                out.put(char(v)); out.put(char(v >> 8));
            }
        }
        return out.good()?0:1;
    }
    if (argc == 3 && std::string(argv[1]) == "--track") {
        const double advance = std::stod(argv[2]);
        aura::Captions track;
        track.Enable(true);
        track.Submit(false, "Why is the sky blue?", 0);
        track.Sentence(1,"Sunlight scatters in the air.");
        track.Sentence(2501,"Blue light scatters more than the other colors.");
        track.Seal(6501);
        for (int ms=0;ms<8800;ms+=40) {
            if (ms==8000) track.Finish();
            track.Tick(ms, ms>=1600 && ms<8100,
                       [advance](const char*, size_t n){return int(n*advance+0.5);},
                       ms<1600 ? 0 : ms-1599,false);
            std::cout << ms << '\t' << track.X() << '\t' << track.StripOpacity(ms) << '\t'
                      << track.Opacity(ms) << '\t' << track.assistant << '\t' << track.text << '\n';
        }
        return track.Visible() ? 1 : 0;
    }
    if (argc != 12 && argc != 13)
        return 2;
    const std::string dir = argv[1];
    const int mode = std::stoi(argv[2]);
    const Rect eyes{std::stoi(argv[3]), std::stoi(argv[4]), std::stoi(argv[5]), std::stoi(argv[6])};
    const Rect mouth{std::stoi(argv[7]), std::stoi(argv[8]), std::stoi(argv[9]),
                     std::stoi(argv[10])};
    auto src = Read(dir + "/base.rgb565", 320 * 480), frame = src;
    std::ofstream output(argv[11], std::ios::binary);
    const std::string scenario = argc == 13 ? argv[12] : "default";
    AnimationSettings settings;
    settings.breath_on = scenario != "breathing-disabled";
    settings.hand_on = scenario != "hand-disabled";
    if (mode >= 2) {
        settings.breath_on = scenario == "breathing" || scenario == "idle" || scenario == "speech";
        settings.hand_on = scenario == "hands" || scenario == "idle" || scenario == "speech";
    }
    if (scenario == "fast-breathing")
        settings.breath_ds = 20;
    if (scenario == "slow-breathing")
        settings.breath_ds = 80;
    const bool legacy=scenario=="before-breathing";
    if (legacy) {
        settings.breath_on=true;
        settings.breath_ds=45;
        settings.hand_on=false;
    }
    PurpleSettings enhanced = mode >= 4 ? kAuronMotion : PurpleSettings{};
    const bool combined=scenario=="idle" || scenario=="speech";
    enhanced.breath.on=combined || scenario=="breathing";
    enhanced.hands.on=combined || scenario=="hands";
    enhanced.hair.on=combined || scenario=="hair";
    enhanced.dress.on=mode < 4 && (combined || scenario=="dress");
    LiveMotion motion;
    PurpleMotion purple;
    int64_t pixels=0, changed=0, render_us=0, commands=0;
    std::vector<uint8_t> foreground;
    std::vector<uint16_t> back;
    const bool clean_body=mode>=2 && !legacy;
    const auto path=std::filesystem::path(dir);
    const bool white=path.parent_path().filename()=="white";
    PurpleDamage damage;
    if(clean_body) {
        std::ifstream rgba(path.parent_path().parent_path()/"black"/path.filename()/"body.rgba",std::ios::binary);
        foreground.resize(PurpleSourceBytes(mode));
        if(!rgba.read(reinterpret_cast<char*>(foreground.data()),foreground.size()))
            throw std::runtime_error("Could not open foreground");
        back.resize(PurpleBackPixels(mode));
        assert(mode >= 4 || (eyes.y+eyes.h <= PurpleTop(mode) && mouth.y+mouth.h <= PurpleTop(mode)));
    }
    const auto offset=legacy ? &BaselinePurpleOffset : &Offset;
    for (int i = 0; i < 225; ++i) {
        int t = i * 40;
        const int holds[] = {0, 50, 60, 60, 0};
        const int eye = mode >= 2 && scenario != "blink" && scenario != "idle" && scenario != "speech" ? 0 : EyeFrame(t % 3200, holds);
        const char* eye_name = std::array{"open", "half", "closed"}[eye];
        const char* mouth_name = t % 3000 < 800 && i % 8 < 4 ? "medium" : "closed";
        if (mode >= 2) {
            // Scripted amplitude envelope for the desktop demonstration.
            const float rms = .10f + .10f*std::sin(t*.009f);
            const float thresholds[] = {.015f,.065f,.15f};
            mouth_name = (scenario == "mouth" || scenario == "speech") && t%3000<2300
                ? std::array{"closed","small","medium","wide"}[MouthFrame(rms,thresholds)] : "closed";
        }
        Composite(frame.data(), eyes,
                  Read(dir + "/eyes/eyes_" + eye_name + ".rgb565", eyes.w * eyes.h).data());
        Composite(frame.data(), mouth,
                  Read(dir + "/mouth/mouth_" + mouth_name + ".rgb565", mouth.w * mouth.h).data());
        if (scenario == "runtime-speed-change" && t == 4000) {
            settings.breath_ds = 20;
            settings.hand_ds = 75;
        }
        auto pose = motion.Step(t, settings, 3, (mode & 1) ? 3 : 2);
        if (mode>=2 && !legacy)
            pose.purple=purple.Step(t,enhanced);
        const auto now=std::chrono::steady_clock::now();
        if(clean_body) {
            const auto untouched=frame;
            for(int y=PurpleTop(mode);y<PurpleBottom(mode);y+=8) {
                ComposePurpleBand(src.data(),foreground.data(),back.data(),mode,pose,{0,y,320,8},white);
                if (i%17==0) assert(frame==untouched);  // Simulated refresh between strips.
            }
            RetainFacePatch(back.data(), frame.data(), mode, eyes);
            RetainFacePatch(back.data(), frame.data(), mode, mouth);
            damage.Build(back.data(),frame.data(),mode);
            changed+=damage.Different();
            pixels+=damage.SentPixels();
            damage.Commit(back.data(),frame.data(),[&](Rect r) {
                bool dma_busy=false;
                int last_y=r.y;
                TransferRows(r.y,r.w,r.h,[&](int first,int rows){
                    assert(!dma_busy && first+r.y==last_y);
                    assert(r.w*rows<=kDmaPixels);
                },[&](int y,int rows){
                    assert(!dma_busy && y==last_y);
                    dma_busy=true; ++commands;
                    last_y+=rows; dma_busy=false;  // Completion event.
                });
                assert(!dma_busy && last_y==r.y+r.h);
            });
            if (i%17==0) {
                auto expected=untouched;
                std::copy(back.begin(),back.end(),expected.begin()+PurpleTop(mode)*320);
                assert(frame==expected);
                for (auto rect : {eyes, mouth})
                    for (int y=rect.y; y<rect.y+rect.h; ++y) {
                        const auto pos = y*320+rect.x;
                        assert(std::equal(frame.begin()+pos, frame.begin()+pos+rect.w, untouched.begin()+pos));
                    }
                damage.Build(back.data(),frame.data(),mode);
                assert(damage.Count()==0);
            }
            if (scenario=="disabled")
                assert(frame==src);
        } else {
            PoseRegions(mode,[&](Rect r) {
                auto dirty=RenderRegion(src.data(),frame.data(),mode,pose,r,offset);
                if(dirty.w>0) pixels+=dirty.w*dirty.h;
            });
            if(i%17==0) {
                auto reference=src;
                RenderRegion(src.data(),reference.data(),mode,pose,{0,0,320,480},offset);
                Composite(reference.data(),eyes,
                          Read(dir+"/eyes/eyes_"+eye_name+".rgb565",eyes.w*eyes.h).data());
                Composite(reference.data(),mouth,
                          Read(dir+"/mouth/mouth_"+mouth_name+".rgb565",mouth.w*mouth.h).data());
                assert(reference==frame);
            }
        }
        render_us+=std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-now).count();
        output.write(reinterpret_cast<const char*>(frame.data()), frame.size() * 2);
    }
    std::cout<<"Mode "<<mode<<" "<<scenario<<": "<<pixels/225
             <<" planned pixels/pose, "<<changed/225<<" changed pixels, "
             <<render_us/225<<" us/pose (host)\n";
    if(clean_body && scenario=="idle") {
        const double payload=(3*pixels+11*commands)/225.0;
        std::cout<<"Mode "<<mode<<" simulated SPI payload "<<payload<<" bytes/pose";
        for(int rate:{10,20,27,40}) std::cout<<", "<<rate<<" MHz "<<payload*8/rate/1000<<" ms";
        std::cout<<"\n";
    }
    return output ? 0 : 1;
}
