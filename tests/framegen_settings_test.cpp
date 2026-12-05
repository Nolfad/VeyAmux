#include "EnhanceChain.h"
#include <cassert>
using namespace veyamux;
static_assert(int(FrameGenMode::Off)==0);
static_assert(int(FrameGenMode::LsfgFixed)==2);
static_assert(int(FrameGenMode::LsfgFixed3)==3);
static_assert(int(FrameGenMode::FsrFree)==5);
static_assert(int(FrameGenMode::NvidiaVfg)==6);
static_assert(int(FrameGenMode::VeyAmux)==7);
static_assert(int(FrameGenMode::Afmf)==8);
static_assert(int(Upscaler::NvidiaDlss)==4);
static_assert(int(Upscaler::AmdFsr4)==5);
static_assert(frameGenFromSetting(0)==FrameGenMode::Off);
static_assert(frameGenFromSetting(1)==FrameGenMode::LsfgFixed);
static_assert(frameGenFromSetting(2)==FrameGenMode::LsfgFixed);
static_assert(frameGenFromSetting(3)==FrameGenMode::LsfgFixed3);
static_assert(frameGenFromSetting(4)==FrameGenMode::LsfgFixed);
static_assert(frameGenFromSetting(5)==FrameGenMode::VeyAmux);
static_assert(frameGenFromSetting(6)==FrameGenMode::NvidiaVfg);
static_assert(frameGenFromSetting(7)==FrameGenMode::VeyAmux);
static_assert(frameGenFromSetting(8)==FrameGenMode::Afmf);
static_assert(frameGenFromSetting(99)==FrameGenMode::Off);
static_assert(frameGenFromSetting(-1)==FrameGenMode::Off);
int main() {
    EnhanceSettings s;
    for(int i=0; i<=8; ++i) {
        s.frameGen=static_cast<FrameGenMode>(i);
        s.fgPaused=false;
        s.fgMult=4;
        assert(s.nvidiaFg()==(i==6));
        assert(s.fsrFg()==(i==5||i==7));
        assert(s.lsfgFg()==(i==2||i==3));
        assert(s.inAppMult()==(i==7?4:2));
        s.fgPaused=true;
        assert(!s.nvidiaFg() && !s.fsrFg());
    }
}
