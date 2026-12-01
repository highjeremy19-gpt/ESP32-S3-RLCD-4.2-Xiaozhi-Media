#include "home_policy.h"
#include <cassert>
#include <cmath>
using namespace weather_clock;
int main() {
    assert(home_wrap(0,0)==-1 && home_wrap(4,1)==0);
    assert(home_wrap(-1,7)==6 && home_wrap(7,7)==0);
    HomeDial d;
    d.snap(6); d.step(1,100); d.sample(220);
    assert(d.position>6 && d.position<7 && home_wrap(d.target,7)==0);
    float shown=d.position; d.step(1,220);
    assert(std::abs(d.from-shown)<0.001f);
    d.sample(460); assert(!d.moving && d.position==8);
    d.snap(0); d.step(-1,UINT32_MAX-100); d.sample(150);
    assert(!d.moving && d.position==-1 && home_wrap(d.target,7)==6);
}
