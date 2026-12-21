#include "sb/motion.h"
#include <cmath>
#include <initializer_list>

namespace sb {
namespace {
constexpr double pi = 3.14159265358979323846;
double smooth(double x) { x = std::clamp(x, 0.0, 1.0); return x*x*(3-2*x); }
double endSlope(double h0, double h1, double d0, double d1) {
    double v = ((2*h0+h1)*d0-h0*d1)/(h0+h1);
    if (v*d0 <= 0) return 0;
    if (d0*d1 < 0 && std::abs(v)>3*std::abs(d0)) return 3*d0;
    return v;
}
}

void SpeedCurve::factory(int which) {
    gesture = std::clamp(which, 0, 7);
    entry = gesture == 2 || gesture == 3 ? 1 : gesture == 1 ? 2 : 0;
    reboundLo = reboundHi = correction = 0;
    auto set = [&](std::initializer_list<Point> p) {
        count = int(p.size()); std::copy(p.begin(), p.end(), points.begin());
        duration = points[count-1].t;
    };
    switch (gesture) {
    case 0:
        set({{0,.13},{.07,.18},{.23,.42},{.44,.95},{.6,1.32},{.81,1.19},{1.02,.97},{1.16,1.025},{1.34,1}});
        reboundLo=.41; reboundHi=1.04; break;
    case 1:
        set({{0,1},{.008,2.76},{.052,2.61},{.11,1.95},{.166,1.6},{.21,1.4},{.26,1.23},{.32,1.11},{.4,.86},{.48,1.015},{.54,1}});
        break;
    case 2:
        set({{0,1},{.006,2.2},{.094,2.2},{.15,1.8},{.217,1.92},{.268,1.54},{.318,1.22},{.368,1.16},{.424,1}});
        break;
    case 3:
        set({{0,1},{.003,2.92},{.034,2.34},{.081,1.59},{.137,1.4},{.18,1.2},{.236,1},{.29,1}});
        break;
    case 4:
        set({{0,1},{.016,.64},{.051,1.19},{.084,.78},{.119,1.12},{.154,.71},{.194,1.035},{.278,.61},{.52,.32},{.61,.37},{.83,.84},{1.11,1.49},{1.32,1.32},{1.52,.83},{1.67,1.11},{1.8,.93},{1.92,1.038},{2.02,.981},{2.16,1}});
        reboundLo=.8; reboundHi=1.52; break;
    case 5:
        set({{0,1},{.16,.985},{.39,.82},{.75,.42},{1.06,.135},{1.25,.09},{1.5,.41},{1.85,1.03},{2.12,1.49},{2.5,1.33},{2.81,.94},{3.04,1.035},{3.4,1}});
        reboundLo=1.74; reboundHi=2.87; break;
    case 6:
        set({{0,1},{.009,.57},{.033,1.11},{.064,.69},{.088,1.08},{.132,.53},{.16,1.03},{.19,.79},{.251,.64},{.352,1.24},{.429,1.08},{.531,.82},{.647,1.135},{.75,.92},{.846,1.064},{.936,.951},{1.021,1.033},{1.11,.978},{1.19,1.014},{1.285,.993},{1.41,1}});
        reboundLo=.3; reboundHi=.72; break;
    default:
        set({{0,1},{.07,.85},{.21,1.12},{.34,.94},{.47,1.07},{.59,.956},{.695,1.025},{.8,.987},{.97,1}});
        reboundLo=.07; reboundHi=.45; break;
    }
    compile();
    if (reboundHi > reboundLo) correction = integral()*2/(reboundHi-reboundLo);
}

void SpeedCurve::custom(const double* p) {
    gesture=8; correction=reboundLo=reboundHi=0;
    duration=1;
    count=std::clamp(int(p[kCurveCount]),2,kCurvePoints);
    for (int i=0;i<count;++i) points[i]={p[kCurveTime0+3*i],p[kCurveTime0+3*i+1],p[kCurveTime0+3*i+2]};
    std::sort(points.begin(),points.begin()+count,[](Point a,Point b){return a.t<b.t;});
    points[0].t=0; points[count-1].t=1;
    // Separate coincident host-automated points deterministically.
    for (int i=1;i<count-1;++i) points[i].t=std::clamp(points[i].t,points[i-1].t+1e-5,1-(count-1-i)*1e-5);
    compile();
    entry=int(p[kCurveEntry]);
    reboundLo=p[kReboundLo]; reboundHi=p[kReboundHi];
    if(reboundHi>reboundLo+1e-5) correction=integral()*2/(reboundHi-reboundLo);
}

void SpeedCurve::compile() {
    std::array<double,kCurvePoints> h{},d{};
    for(int i=0;i<count-1;++i) {
        h[i]=points[i+1].t-points[i].t;
        d[i]=(points[i+1].speed-points[i].speed)/h[i];
    }
    if(count==2) { slopes[0]=slopes[1]=d[0]; return; }
    slopes[0]=endSlope(h[0],h[1],d[0],d[1]);
    slopes[count-1]=endSlope(h[count-2],h[count-3],d[count-2],d[count-3]);
    for(int i=1;i<count-1;++i) {
        const double w1=2*h[i]+h[i-1],w2=h[i]+2*h[i-1];
        slopes[i]=d[i-1]*d[i]<=0 ? 0 : (w1+w2)/(w1/d[i-1]+w2/d[i]);
    }
}
double SpeedCurve::raw(double t) const {
    if(t<=0) return points[0].speed;
    if(t>=duration) return points[count-1].speed;
    int i=0; while(i<count-2 && points[i+1].t<t) ++i;
    const auto a=points[i], b=points[i+1];
    const double h=b.t-a.t, x=(t-a.t)/h, x2=x*x, x3=x2*x;
    const double cubic=(2*x3-3*x2+1)*a.speed+(x3-2*x2+x)*h*slopes[i]
        +(-2*x3+3*x2)*b.speed+(x3-x2)*h*slopes[i+1];
    return (a.speed+(b.speed-a.speed)*x)*(1-a.smooth)+cubic*a.smooth;
}
double SpeedCurve::integral() const {
    double sum=0;
    for(int i=0;i<count-1;++i) {
        const double h=points[i+1].t-points[i].t;
        sum+=h*((points[i].speed+points[i+1].speed)/2-1)
            +points[i].smooth*h*h*(slopes[i]-slopes[i+1])/12;
    }
    return sum;
}
double SpeedCurve::rate(double t) const {
    double v=raw(t);
    if(t>reboundLo && t<reboundHi) {
        const double w=std::sin(pi*(t-reboundLo)/(reboundHi-reboundLo));
        v-=correction*w*w;
    }
    return v;
}

void Motion::prepare(double sr,double latency) { sr_=sr; latency_=latency; reset(); }
void Motion::reset() {
    offset_=oldOffset_=splice_=u_=du_=time_=shakeTime_=shakePhase_=noise_=noiseTarget_=noiseTime_=0;
    rate_=previousRate_=manual_=heldSpeed_=oldRate_=curveMix_=1;
    active_=frozen_=brake_=cancelling_=false; mode_=0; random_=1; spliceCount_=0;
    firstFrame_=false;
}
void Motion::splice() {
    if(splice_>0) return;
    oldOffset_=offset_; oldRate_=rate_; offset_=0; splice_=1; ++spliceCount_;
}
void Motion::cancel() {
    splice(); cancelling_=true; active_=frozen_=brake_=false; u_=du_=0; manual_=1;
    rate_=previousRate_=1; shakeTime_=0;
}
void Motion::trigger(const double* p,uint64_t key,double velocity) {
    if(int(p[kMotionMode])==3) { action(kHit,velocity,p,key); return; }
    if(int(p[kMotionMode])!=2) return;
    if(int(p[kGesture])==8) curve_.custom(p); else curve_.factory(int(p[kGesture]));
    duration_=p[kDuration]/1000; depth_=p[kDepth]/100*velocity;
    time_=0; active_=true; cancelling_=false;
    firstFrame_=true;
    previousRate_=1+(curve_.rate(0)-1)*depth_;
    if(curve_.entry==1)
        offset_-=curve_.integral()/curve_.duration*duration_*depth_*sr_;
    random_=key ^ (uint64_t(p[kSeed])+1)*0x9e3779b97f4a7c15ULL;
}
void Motion::action(uint32_t id,double amount,const double* p,uint64_t key) {
    if(id==kBrake) { brake_=amount>0; return; }
    if(id==kFreeze) { frozen_=amount>0; heldSpeed_=rate_; return; }
    if(amount<=0) return;
    cancelling_=false;
    if(id==kLetGo) { frozen_=brake_=false; return; }
    random_=key ^ (uint64_t(p[kSeed])+1)*0x9e3779b97f4a7c15ULL;
    const double impulse=amount*p[kDepth]/100*p[kVelocity]/100*12/std::sqrt(p[kInertia]/100);
    if(id==kHit) du_=std::clamp(du_-impulse,-80.0,80.0);
    if(id==kPush) du_=std::clamp(du_+impulse,-80.0,80.0);
    if(id==kShake) { shakeTime_=p[kDuration]/1000; du_=std::clamp(du_-impulse,-80.0,80.0); }
}
void Motion::tick(const double* p) {
    const int mode=int(p[kMotionMode]);
    if(mode!=mode_) { if(mode_!=0) cancel(); mode_=mode; cancelling_=false; }
    const double dt=1/sr_;
    if(splice_>0) {
        oldOffset_+=oldRate_-1;
        splice_=std::max(0.0,splice_-dt/.012);
    }
    if(cancelling_) {
        rate_=previousRate_=1;
        if(splice_==0) cancelling_=false;
        return;
    }
    manual_+=(p[kSpeed]-manual_)*(1-std::exp(-dt/(p[kInertia]/1000)));
    double base=mode==1 ? 1+(manual_-1)*p[kDepth]/100 : 1;
    curveMix_=1;
    if(active_) {
        const double t=std::min(time_/duration_,1.0)*curve_.duration;
        base=1+(curve_.rate(t)-1)*depth_;
        if(curve_.entry==1) {
            const double x=std::clamp(time_/.009,0.0,1.0);
            curveMix_=std::pow(std::sin(x*pi/2),2);
        } else if(curve_.entry==2) {
            const double x=std::clamp((duration_-time_)/.047,0.0,1.0);
            curveMix_=std::pow(std::sin(x*pi/2),2);
        }
        if(time_>=duration_) {
            active_=false;
            if(curve_.entry==2) { offset_=0; curveMix_=0; }
        }
        time_+=dt;
    }
    const double omega=2*pi*p[kTension]/std::sqrt(p[kInertia]/100);
    noiseTime_-=dt;
    if(noiseTime_<=0) {
        random_^=random_<<13; random_^=random_>>7; random_^=random_<<17;
        noiseTarget_=double(random_>>11)*(2.0/9007199254740992.0)-1;
        noiseTime_=.03;
    }
    noise_+=(noiseTarget_-noise_)*(1-std::exp(-dt/.02));
    double force=0;
    if(shakeTime_>0) {
        shakePhase_+=dt*7;
        force=15*std::sin(2*pi*shakePhase_)*p[kDepth]/100;
        shakeTime_-=dt;
    }
    const double target=brake_ ? -.85 : 0;
    const double chaos=p[kChaos]/100;
    force+=noise_*chaos*10*std::min(1.0,std::abs(u_)+std::abs(du_)/10);
    if(!frozen_) {
        du_+=(omega*omega*(target-u_)-2*p[kDamping]*omega*du_+force)*dt;
        u_=std::clamp(u_+du_*dt,-2.0,3.0);
    }
    const double asym=1+(u_>=0 ? 1 : -1)*p[kAsymmetry]/100*.8;
    rate_=frozen_ ? heldSpeed_ : std::clamp(base+u_*asym,0.0,4.0);
    const bool recovering=!active_ && !frozen_ && !brake_ && (mode!=1 || std::abs(manual_-1)<.001);
    if(recovering && std::abs(u_)<.08 && std::abs(du_)<.5) {
        if(p[kSync]>.5 && std::abs(offset_)>1) splice();
        else rate_=std::clamp(rate_-std::clamp(offset_/sr_/.35,-.5,.5),0.0,4.0);
    }
    if(!firstFrame_) offset_+=(previousRate_+rate_)*.5-1;
    firstFrame_=false;
    previousRate_=rate_;
    // Keep both crossfade heads within recorded history, with 100 ms for the splice.
    if(offset_>latency_-.1*sr_-64 || offset_<-3.8*sr_) splice();
    if(!active_ && std::abs(offset_)<1e-6 && std::abs(rate_-1)<1e-7) offset_=0;
}
double Motion::sample(const float* b,uint32_t mask,double pos,double rate) {
    const int64_t i=int64_t(std::floor(pos));
    const double f=pos-i;
    if(std::abs(f)<1e-10 && rate<=1) return b[uint32_t(i)&mask];
    double sum=0, norm=0;
    const double scale=std::max(1.0,rate);
    for(int k=-31;k<=32;++k) {
        const double d=k-f;
        const double a=pi*d/scale;
        const double sinc=std::abs(a)<1e-12 ? 1 : std::sin(a)/a;
        const double w=sinc*(.42+.5*std::cos(pi*d/32)+.08*std::cos(pi*d/16));
        sum+=w*b[uint32_t(i+k)&mask]; norm+=w;
    }
    return sum/norm;
}
void Motion::read(const float* const* b,uint32_t mask,uint32_t write,int channels,const double* dry,double* wet) const {
    const double pos=double(write)-latency_;
    for(int c=0;c<channels;++c) {
        const double x=sample(b[c],mask,pos+offset_,rate_);
        wet[c]=dry[c]+curveMix_*(x-dry[c]);
        if(rate_<.02) wet[c]*=smooth(rate_/.02);
        if(splice_>0) {
            const double old=sample(b[c],mask,pos+oldOffset_,oldRate_);
            wet[c]+=smooth(splice_)*(old-wet[c]);
        }
    }
}
} // namespace sb
