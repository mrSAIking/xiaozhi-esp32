#include <cassert>
#include <vector>
#include "purple_compositor.h"
#include "aura_orb.h"
#include "lcd_strips.h"
int main() {
    avatar::AnimationSettings a;
    assert(avatar::AnimationSettings::Decode(a.Encode()).Encode() == a.Encode());
    avatar::LiveMotion live;
    auto old = live.Step(0, a, 3, 2);
    old = live.Step(400, a, 3, 2);
    a.breath_ds = 20;
    a.hand_ds = 100;
    auto same = live.Step(400, a, 3, 2);
    assert(old.breath == same.breath && old.arm[0] == same.arm[0]);
    a.breath_on = false;
    a.hand_on = false;
    same = live.Step(400, a, 3, 2);
    assert(same.breath == old.breath);
    auto neutral = live.Step(1200, a, 3, 2);
    assert(neutral.breath == 0 && neutral.arm[0] == 0 && neutral.arm[1] == 0);
    assert(avatar::AnimationSettings::Decode(0).breath_ds == 36);
    assert(avatar::AnimationSettings::Decode(a.Encode()).hand_ds == 100);
    using namespace avatar;
    static_assert(sizeof(PurpleSettings::Record)==13);
    assert(MigratePurpleSettings(0).breath.ds==45);
    const auto migrated=MigratePurpleSettings(a.Encode());
    assert(!migrated.breath.on && migrated.breath.ds==20 && migrated.hands.ds==100);
    assert(migrated.hair.ds==60 && migrated.dress.intensity==20);
    assert(PurpleSettings::Decode(migrated.Encode(),{})==migrated);
    auto invalid=migrated.Encode();
    invalid[9]=101;
    assert(PurpleSettings::Decode(invalid,{})==PurpleSettings{});
    PurpleMotion moving;
    PurpleSettings both;
    moving.Step(0,both);
    auto all=moving.Step(650,both);
    assert(all.breath>0 && all.arms[0]!=all.arms[1] && all.hair[0]!=all.hair[1]);
    assert(all.dress!=0);
    both.hair.on=false;
    const auto still=moving.Step(650,both);
    assert(still.hair[0]==all.hair[0]);
    const auto partial=moving.Step(760,both);
    assert(std::abs(partial.hair[0])<std::abs(all.hair[0]));
    const auto hair_quiet=moving.Step(1300,both);
    assert(hair_quiet.hair[0]==0 && hair_quiet.breath>0 && hair_quiet.dress!=0);

    for(int mode:{2,3}) {
        const bool half=mode==3;
        const auto xy=[half](int x,int y){return std::array<int,2>{
            half ? (x-42)/2 : int((x+378)/4.625),half ? (y+16)/2 : int((y+24)/4.625)};};
        const auto sample=[&](const Pose& p,int x,int y){
            auto q=xy(x,y);return Offset(p,mode,q[0],q[1]);};
        Pose breath_pose;
        breath_pose.purple.breath=1;
        const auto left_shoulder=sample(breath_pose,199,395);
        const auto right_shoulder=sample(breath_pose,525,395);
        const auto logo_l=sample(breath_pose,337,418),logo_r=sample(breath_pose,389,430);
        assert(left_shoulder.y>=400 && right_shoulder.y>=400);
        assert(logo_l.x==0 && logo_r.x==0 && logo_l.y==logo_r.y);
        const auto neck=sample(breath_pose,362,312);
        assert(neck.x==0 && neck.y==0);
        Pose loaded;
        loaded.purple={1,{1,-1},{1,-1},1};
        const auto waist=sample(loaded,360,663);
        assert(waist.x==0 && waist.y==0);
        for(int y=0;y<480;y+=8) {
            for(int x=0;x<=320;x+=8) {
                auto v=Offset(loaded,mode,x,y);
                assert(std::abs(v.x)<6*256 && std::abs(v.y)<5*256);
                if(y<(half?152:72) || (!half && y>=264))
                    assert(v.x==0 && v.y==0);
            }
        }
        std::vector<uint16_t> source(320*480);
        for(size_t i=0;i<source.size();++i)
            source[i]=uint16_t(i*137);
        auto frame=source, full=source;
        auto draw=[&](const Pose& pose){
            PoseRegions(mode,[&](Rect r){RenderRegion(source.data(),frame.data(),mode,pose,r);});
        };
        draw(loaded);
        RenderRegion(source.data(),full.data(),mode,loaded,{0,0,320,480});
        assert(frame==full && frame!=source);
        draw({});
        assert(frame==source);
    }
    std::vector<uint16_t> image(320 * 480);
    image[120 * 320 + 160] = 0xffff;
    assert(SampleAt(image.data(), 160 * 256, 120 * 256) == 0xffff);
    assert(SampleAt(image.data(), 160 * 256 + 128, 120 * 256) == 0x8410);
    assert(SampleAt(image.data(), -200, -20) == 0);
    PurpleSettings off;
    off.breath.on=off.hands.on=off.hair.on=off.dress.on=false;
    assert(moving.Step(1950,off).Neutral());
    // Red at half coverage samples to the same position on either background.
    std::vector<uint8_t> rgba(PurpleSourceBytes(2));
    rgba[0]=rgba[3]=128;
    const int y0=PurpleSourceTop(2)*256;
    assert(SampleForeground(rgba.data(),2,0,y0,false)==0x8000);
    assert(SampleForeground(rgba.data(),2,0,y0,true)==0xfbef);
    assert(SampleForeground(rgba.data(),2,256,y0,false)==0x0000);
    assert(SampleForeground(rgba.data(),2,256,y0,true)==0xffff);
    for(bool white:{false,true}) {
        const uint16_t bg=white ? 0xffff : 0;
        std::vector<uint16_t> front(320*480,bg), back(PurpleBackPixels(2),bg);
        const auto original=front;
        const auto top=PurpleTop(2);
        // Simulate completed private strips with two unrelated sprites.
        for(int y=top;y<PurpleBottom(2);y+=8) {
            ComposePurpleBand(original.data(),rgba.data(),back.data(),2,{}, {0,y,320,8},white);
            assert(front==original);
        }
        back[81]=0x1234;
        back[(top+9-top)*320+264]=0xabcd;
        PurpleDamage damage;
        damage.Build(back.data(),front.data(),2);
        assert(damage.Different()==2 && damage.Count()==2 && damage.SentPixels()==2);
        assert(front==original);
        damage.Commit(back.data(),front.data(),[&](Rect){
            assert(front[top*320+81]==0x1234);
            assert(front[(top+9)*320+264]==0xabcd);
        });
        assert(front[320*44+100]==bg);
        std::fill(back.begin(),back.end(),bg);
        damage.Build(back.data(),front.data(),2);
        damage.Commit(back.data(),front.data(),[](Rect){});
        assert(front==original);
    }
    // The converter can reuse its strip only after mocked DMA completion.
    for(int width:{17,160,320}) {
        bool owns=false;
        int row=13;
        TransferRows(13,width,91,[&](int first,int rows){
            assert(!owns && row==first+13 && width*rows<=kDmaPixels);
        },[&](int y,int rows){
            owns=true;
            assert(row==y);
            row+=rows;
            owns=false;
        });
        assert(!owns && row==104);
    }
    for (int mode : {0, 1}) {
        MotionConfig cfg{3600, 3, 4000, 4500, 3};
        for (int t = 0; t < 18000; t += 40) {
            auto a = MakePose(t, cfg), b = MakePose(t + 1, cfg);
            for (int y : {20, 45, 60, 123, 166, 238, 312, 479}) {
                auto v = Offset(a, mode, 160, y), w = Offset(b, mode, 160, y);
                assert(std::abs(v.x - w.x) < 4 && std::abs(v.y - w.y) < 4);
                if (y <= (mode ? 208 : 72) || (!mode && y > 280))
                    assert(v.x == 0 && v.y == 0);
            }
        }
        auto pose = MakePose(1830, cfg);
        auto neutral = Pose{};
        std::vector<uint16_t> frame(320 * 480);
        Rect patch{150, mode ? 120 : 45, 18, 8};
        std::vector<uint16_t> mark(patch.w * patch.h, 0xffff);
        std::fill(image.begin(), image.end(), 0);
        Composite(image.data(), patch, mark.data());
        RenderRegion(image.data(), frame.data(), mode, pose, {0, 0, 320, 480});
        auto full = frame;
        RenderRegion(image.data(), frame.data(), mode, neutral, {0, 0, 320, 480});
        RenderRegion(image.data(), frame.data(), mode, pose, patch);
        assert(frame == full && std::count(frame.begin(), frame.end(), 0xffff) > 40);
    }
    static_assert(orb::RestoreVisual(-1) == orb::Visual::Aura);
    static_assert(orb::RestoreVisual(0) == orb::Visual::Aura);
    static_assert(orb::RestoreVisual(1) == orb::Visual::Aura);
    static_assert(orb::RestoreVisual(2) == orb::Visual::Orb);
    static_assert(orb::RestoreVisual(3) == orb::Visual::Auron);
    const auto auron_saved = kAuronMotion.Encode();
    assert(PurpleSettings::Decode(auron_saved, PurpleSettings{}) == kAuronMotion);
    for (int mode : {4, 5}) {
        auto from_source = [mode](float x, float y) {
            const float scale = mode == 5 ? 1.7125f : 3.25f;
            return Delta{int((x - (mode == 5 ? 238.f : -8.f)) / scale), int((y + 12.f) / scale)};
        };
        auto sample = [&](Pose p, float x, float y) {
            auto point = from_source(x,y);
            return Offset(p, mode, point.x, point.y);
        };
        Pose hair{}, hand{}, breath{};
        hair.purple.hair[0] = hair.purple.hair[1] = 1.f;
        hand.purple.arms[0] = 1.f;
        hand.purple.arms[1] = .25f;
        breath.purple.breath = 1.f;
        assert(sample(hair, 500, 40).x != 0);
        assert(sample(hair, 484, 130).x == 0);
        assert(std::abs(sample(hand, 322, 690).x) > std::abs(sample(hand, 704, 690).x));
        assert(sample(breath, 370, 300).y > 0 && sample(breath, 510, 300).y > 0);
        assert(sample(breath, 516, 179).y == 0);
        std::vector<uint16_t> frame(320*480, 0), back(PurpleBackPixels(mode), 0xffff);
        const Rect eye{141, 47, 39, 13};
        const Rect mouth{150, 71, 20, 12};
        RetainFacePatch(back.data(), frame.data(), mode, eye);
        RetainFacePatch(back.data(), frame.data(), mode, mouth);
        PurpleDamage damage;
        damage.Build(back.data(), frame.data(), mode);
        damage.Commit(back.data(), frame.data(), [](Rect){});
        assert(frame[eye.y*320+eye.x] == 0 && frame[mouth.y*320+mouth.x] == 0);
        assert(frame[eye.y*320+eye.x-1] == 0xffff);
    }
}
