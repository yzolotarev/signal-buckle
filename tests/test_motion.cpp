#include "sb/engine.h"
#include "sb/state.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static int failures=0;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); ++failures; } } while(0)

static std::vector<float> render(double sr,int block,bool impulses,bool side=false) {
    sb::Engine engine;
    engine.setParam(sb::kMotionMode,3);
    engine.setParam(sb::kChaos,37);
    engine.setParam(sb::kSidechain,side?1:0);
    engine.prepare(sr,2,sb::Engine::kMotionLatencyMs);
    const int N=int(sr*8);
    std::vector<float> in(N), out(N), right(N), sc(N);
    for(int i=0;i<N;++i) in[i]=float(.2*std::sin(2*3.141592653589793*330*i/sr));
    for(int j=0;j<10;++j) {
        const int n=int(sr*(1+j*.08));
        for(int i=0;i<32;++i) sc[n+i]=.8f;
    }
    int at=0,hit=0;
    while(at<N) {
        if(impulses && hit<10 && at==int(sr*(1+hit*.08))) {
            engine.impact(sb::kHit,.7,at); ++hit;
        }
        int end=std::min(N,at+block);
        if(impulses && hit<10) end=std::min(end,int(sr*(1+hit*.08)));
        const float* ip[]={in.data()+at,in.data()+at};
        float* op[]={out.data()+at,right.data()+at};
        engine.process(ip,op,end-at,side?sc.data()+at:nullptr);
        at=end;
    }
    CHECK(out==right);
    for(float v:out) CHECK(std::isfinite(v) && std::abs(v)<=1);
    CHECK(std::abs(engine.motion().offsetMs())<1);
    return out;
}
int main(int argc,char** argv) {
    if(argc>1 && std::strcmp(argv[1],"--curves")==0) {
        for(int k=0;k<8;++k) {
            sb::SpeedCurve c; c.factory(k);
            for(int n=0;n<=int(std::round(c.duration*48000));n+=48)
                std::printf("%d %.9f %.12f\n",k,n/48000.0,c.rate(n/48000.0));
        }
        return 0;
    }
    sb::ParamSet p;
    p.v[sb::kMotionMode]=2;
    for(double sr:{44100.,48000.,96000.}) {
        for(int k=0;k<8;++k) {
            sb::SpeedCurve c; c.factory(k);
            sb::Motion m; m.prepare(sr,sr*1.5);
            p.v[sb::kGesture]=k; p.v[sb::kDuration]=c.duration*1000;
            m.trigger(p.v,123);
            double low=4,high=0;
            for(int i=0;i<int(sr*(c.duration+4));++i) {
                m.tick(p.v); low=std::min(low,m.speed()); high=std::max(high,m.speed());
                CHECK(std::isfinite(m.speed()) && m.speed()>=0 && m.speed()<=4);
                CHECK(m.offsetMs()>-4000 && m.offsetMs()<1500);
            }
            CHECK(high-low>.1);
            CHECK(std::abs(m.offsetMs())<.1);
            CHECK(m.splices()==0);
            // Editable copies must preserve factory movement including rebound compensation.
            sb::ParamSet edit;
            edit.v[sb::kCurveCount]=c.count;
            edit.v[sb::kReboundLo]=c.reboundLo/c.duration;
            edit.v[sb::kReboundHi]=c.reboundHi/c.duration;
            edit.v[sb::kCurveEntry]=c.entry;
            for(int i=0;i<c.count;++i) {
                edit.v[sb::kCurveTime0+3*i]=c.points[i].t/c.duration;
                edit.v[sb::kCurveTime0+3*i+1]=c.points[i].speed;
                edit.v[sb::kCurveTime0+3*i+2]=1;
            }
            sb::SpeedCurve copied; copied.custom(edit.v);
            for(int i=0;i<1000;++i) CHECK(std::abs(c.rate(c.duration*i/1000)-copied.rate(i/1000.0))<1e-9);
        }
    }
    // Ten impulses accumulate in the existing oscillator, rather than retriggering it.
    p.v[sb::kMotionMode]=3; p.v[sb::kChaos]=0;
    sb::Motion single,multiple; single.prepare(48000,72000); multiple.prepare(48000,72000);
    single.action(sb::kHit,.5,p.v,1); multiple.action(sb::kHit,.5,p.v,1);
    for(int n=0;n<480;++n) { single.tick(p.v); multiple.tick(p.v); }
    multiple.action(sb::kHit,.5,p.v,2);
    for(int n=0;n<480;++n) { single.tick(p.v); multiple.tick(p.v); }
    CHECK(multiple.speed()<single.speed());
    // Finite buffer repeatedly recovers even when speed never returns to normal.
    p.v[sb::kMotionMode]=1; p.v[sb::kSpeed]=4;
    sb::Motion bounded; bounded.prepare(48000,72000);
    for(int n=0;n<48000*30;++n) {
        bounded.tick(p.v);
        CHECK(bounded.offsetMs()<1500 && bounded.offsetMs()>-4000);
    }
    CHECK(bounded.splices()>10);
    p.v[sb::kSpeed]=0;
    for(int n=0;n<48000*30;++n) { bounded.tick(p.v); CHECK(bounded.offsetMs()>-4000); }
    CHECK(bounded.speed()<1e-6);
    // State includes point data, excludes held actions, and restores old projects in Legacy.
    p.v[sb::kCurveTime0+1]=2.7; p.v[sb::kFreeze]=1;
    auto state=sb::saveState(p); sb::ParamSet loaded;
    CHECK(sb::loadState(state.data(),state.size(),loaded));
    CHECK(loaded.v[sb::kCurveTime0+1]==2.7 && loaded.v[sb::kFreeze]==0);
    const uint8_t old[]={0x53,0x42,0x53,0x54,1,0,0,0,0,0,0,0};
    CHECK(sb::loadState(old,sizeof old,loaded) && loaded.v[sb::kMotionMode]==0);
    for(double sr:{44100.,48000.,96000.}) {
        CHECK(render(sr,64,true)==render(sr,511,true));
        const auto detected=render(sr,127,false,true);
        CHECK(detected==render(sr,1024,false,true));
        CHECK(detected!=render(sr,512,false,false));
    }
    std::printf("Motion tests: %s (%d failures)\n",failures?"FAIL":"PASS",failures);
    return failures?1:0;
}
