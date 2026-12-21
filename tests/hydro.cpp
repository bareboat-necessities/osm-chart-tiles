#include <osea/hydro.hpp>
using namespace osea::hydro;
int main() {
    Block b;
    b.source={{"source","fixture"},{"survey","unknown"},{"datum","LAT"},{"quality","unknown"},
              {"units","m"},{"factor",100},{"kind","chart"},{"restrictions","evaluation"}};
    b.points={{-10,100,-12},{1,2,0},{5,7,111}};
    b.shapes={{Json{{"lower",0}},{{{0,0},{100,0},{100,100},{0,0}}},true},
              {Json{{"depth",2}},{{{100,100},{100,0},{0,0}}},false}};
    auto data=encode(b);
    check(data==encode(b) && decode(data)==b);
    auto reject=[](auto f) {
        try { f(); } catch (const std::exception&) { return; }
        throw std::runtime_error("Malformed input accepted");
    };
    data.back()^=1;
    reject([&]{decode(data);});
    data.pop_back();
    reject([&]{decode(data);});
    b.shapes.front().paths[0].pop_back();
    reject([&]{encode(b);});
    b.shapes.clear();
    b.points[0][1]=900000001;
    reject([&]{encode(b);});
    b.points[0]={0,0,1200001};
    reject([&]{encode(b);});
    b.points.clear();
    b.source["factor"]=0;
    reject([&]{encode(b);});
}
