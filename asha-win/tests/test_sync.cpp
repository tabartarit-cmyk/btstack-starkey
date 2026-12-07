#include <cstdio>
#include <random>
#include "sync_logic.hpp"
using namespace asha::win;
int main(){
    int bad=0;
    // 1) mesures reelles du journal : envoi p=19.8, retour de tampon aid1 (0x10) 9.9, aid2 (0x11) 19.7
    {
        SyncPlan s=plan_sync(19.8, /*gauche=aid1*/9.9, /*droite=aid2*/19.7);
        printf("journal reel : ok=%d decalage envoi=%.1f ms, attentes G=%.1f D=%.1f, retard G=%.1f D=%.1f\n",s.ok,s.shift_ms,s.wait_left_ms,s.wait_right_ms,s.delay_left_ms,s.delay_right_ms);
        if(!s.ok|| std::fabs(s.delay_left_ms-9.8)>0.3) bad++;
    }
    // 2) cas aleatoires : contraintes respectees, compensation exacte
    std::mt19937 g(1); std::uniform_real_distribution<double> u(0,20);
    int fails=0; double maxcost=0;
    for(int n=0;n<20000;n++){
        double p=u(g),el=u(g),er=u(g);
        SyncPlan s=plan_sync(p,el,er);
        if(!s.ok){fails++;continue;}
        double wl=sync_wait_ms(p,el,s.shift_ms), wr=sync_wait_ms(p,er,s.shift_ms);
        if(!sync_wait_ok(wl)||!sync_wait_ok(wr)) bad++;
        // apres retard : arrivees egales
        double al=s.shift_ms+wl+s.delay_left_ms, ar=s.shift_ms+wr+s.delay_right_ms;
        if(std::fabs(al-ar)>0.11) bad++;
        double lat=std::fmax(al,ar); if(lat>maxcost) maxcost=lat;
    }
    printf("aleatoire : %d cas sans solution sur 20000 ; latence max apres compensation = %.1f ms\n",fails,maxcost);
    if(fails) bad++;
    // 3) histogramme : mode robuste aux paquets parasites
    PhaseHistogram h; std::normal_distribution<double> nd(0,0.3);
    for(int i=0;i<300;i++){ h.add(19.7+nd(g)); if(i%25==0) h.add(5.0);}   // 19,7 ms + parasites
    printf("histogramme : estimation = %.2f ms (attendu ~19.7, autour de la frontiere 0/20)\n",h.estimate());
    if(std::fabs(wrap_ms(h.estimate()-19.7))>0.4 && std::fabs(wrap_ms(h.estimate()-19.7)-20)>0.4) bad++;
    printf(bad?"ECHEC (%d)\n":"OK\n",bad); return bad!=0;
}
