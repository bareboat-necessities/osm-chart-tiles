// Copyright (c) 2026 Mikhail Grushinskiy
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
    auto runs=b;
    auto path=Path{{1,2},{7,8},{13,14},{27,30}};
    runs.shapes.push_back({Json::object(),{path,path},false});
    std::reverse(path.begin(),path.end());
    runs.shapes.push_back({Json::object(),{path,path},false});
    check(decode(encode(runs))==runs);
    auto invalid=b;
    invalid.shapes={Shape{Json::object(),{{{1,1},{2,2}}},false}};
    auto compressed=encode(invalid);
    Bytes raw(ZSTD_getFrameContentSize(compressed.data(),compressed.size()));
    check(ZSTD_decompress(raw.data(),raw.size(),compressed.data(),compressed.size())==raw.size());
    check(raw.at(raw.size()-3)==0);
    // Recompress altered bytes with a valid checksum.
    auto frame=[](const Bytes& raw) {
        Bytes bad(ZSTD_compressBound(raw.size()));
        auto ctx=ZSTD_createCCtx();
        check(ctx!=nullptr);
        ZSTD_CCtx_setParameter(ctx,ZSTD_c_checksumFlag,1);
        auto size=ZSTD_compress2(ctx,bad.data(),bad.size(),raw.data(),raw.size());
        ZSTD_freeCCtx(ctx);
        check(!ZSTD_isError(size));
        bad.resize(size);
        return bad;
    };
    check(raw[2]==7 && decode(frame(raw))==invalid);
    for (auto version : {5,6,8}) {
        raw[2]=version;
        reject([&]{decode(frame(raw));});
    }
    raw[2]=7;
    // Replace the first edge definition with a continuation, so that the
    // topology decoder sees the bad code.
    for (auto code : {1,2,3}) {
        raw[raw.size()-3]=code;
        reject([&]{decode(frame(raw));});
    }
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
