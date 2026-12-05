#include <cstdio>
#include <vector>
#include <cmath>
#include "resampler.hpp"
#include "capture_ring.hpp"
using namespace asha::win;
static double goertzel(const std::vector<float>& x, double f, double fs){
    double w=2*M_PI*f/fs, c=2*std::cos(w), s0=0,s1=0,s2=0;
    for(float v: x){ s0=v+c*s1-s2; s2=s1; s1=s0; }
    double p=s1*s1+s2*s2-c*s1*s2; return std::sqrt(p)*2/x.size();
}
static std::vector<float> run(double in_rate,double f,double amp,double secs){
    StreamResampler rs(in_rate,16000.0); std::vector<float> out;
    long n=(long)(in_rate*secs);
    for(long i=0;i<n;i++){ float v=(float)(amp*std::sin(2*M_PI*f*i/in_rate)); rs.push(v,v,[&](float l,float){ out.push_back(l); }); }
    return out;
}
int main(){
    int bad=0;
    for(double rate: {48000.0,44100.0,16000.0,96000.0}){
        auto y=run(rate,1000.0,10000.0,2.0);
        // ignorer les 0,1 premieres secondes (transitoire)
        std::vector<float> z(y.begin()+1600,y.end());
        double a=goertzel(z,1000.0,16000.0);
        double dur=(double)y.size()/16000.0;
        printf("%6.0f Hz -> 16 kHz : %zu echantillons (%.3f s), amplitude 1 kHz = %.0f (attendu 10000)\n",rate,y.size(),dur,a);
        if(std::fabs(a-10000)>200 || std::fabs(dur-2.0)>0.01) bad++;
    }
    // repliement : 10 kHz a 48 kHz doit etre tres attenue (au-dela de 8 kHz)
    auto y=run(48000.0,10000.0,10000.0,1.0);
    double rms=0; for(size_t i=1600;i<y.size();i++) rms+=y[i]*y[i]; rms=std::sqrt(rms/(y.size()-1600));
    printf("10 kHz @48k : RMS en sortie = %.1f (entree 7071) -> attenuation %.0f dB\n",rms,20*std::log10(rms/7071.0));
    if(rms>200) bad++;
    // 7 kHz @48k doit passer (coupure a 7,2 kHz)
    auto y7=run(48000.0,6000.0,10000.0,1.0); std::vector<float> z7(y7.begin()+1600,y7.end());
    double a7=goertzel(z7,6000.0,16000.0); printf("6 kHz @48k : amplitude = %.0f (attendu ~10000)\n",a7); if(a7<9000) bad++;
    // file
    SpscRing<int,8> q; for(int i=0;i<10;i++) q.push(i); printf("anneau: taille=%zu (attendu 8)\n",q.size()); if(q.size()!=8) bad++;
    int v; q.pop(v); q.discard(3); q.pop(v); printf("anneau: apres pop+discard3 -> %d (attendu 4)\n",v); if(v!=4) bad++;
    printf(bad? "ECHEC (%d)\n":"OK\n",bad); return bad!=0;
}
