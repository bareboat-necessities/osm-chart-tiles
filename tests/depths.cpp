// Copyright (c) 2026 Mikhail Grushinskiy
#include "../generator/hydro_attach.hpp"
// Attach small survey and model layers with the headers of the real sources.
static Vertex at(const osea::Bounds& b,double x,double y) {
    return {int(std::lround((b[0]+(b[2]-b[0])*x)*1e7)),int(std::lround((b[1]+(b[3]-b[1])*y)*1e7))};
}
static Shape contour(const osea::Bounds& b,const char* depth) {
    return {Json{{"layer","DEPCNT"},{"VALDCO",depth},{"SCAMIN","65000"}},{{at(b,.2,.2),at(b,.5,.3),at(b,.8,.2)}},false};
}
static Shape area(const osea::Bounds& b) {
    return {Json{{"layer","DEPARE"},{"DRVAL1","10"},{"DRVAL2","20"},{"SCAMIN","65000"}},
            {{at(b,.2,.2),at(b,.8,.2),at(b,.8,.8),at(b,.2,.8),at(b,.2,.2)}},true};
}
int main(int argc,char** argv) try {
    check(argc==4);
    const fs::path index=argv[1];
    const auto surveys=Json::parse(std::ifstream(argv[2])),registry=Json::parse(std::ifstream(argv[3]));
    Layers cells;
    for(const auto& [tile,id]:std::map<std::string,std::string>{
            {"b4_77500000_540000000.osea","PANGAEA.972152"},
            {"b4_77500000_550000000.osea","PANGAEA.972153"},
            {"b4_80000000_550000000.osea","PANGAEA.972153"}}) {
        Block block;
        block.source=surveys.at(id);
        block.shapes.push_back(contour(osea::tileIdentity(tile).bounds,"20"));
        cells[tile].emplace(id,std::move(block));
    }
    attach(index,cells);
    attachTiles(index,[&](const std::string& tile) {
        const auto where=osea::tileIdentity(tile);
        Layers::mapped_type layers;
        for(const auto& source:registry) {
            const auto id=source.at("dataset").get<std::string>();
            const auto& r=source.at("bounds");
            if((id!="gebco-2026-europe" && id!="de-bsh-north-50m") || source.at("bands").at(where.band-1).empty() ||
               r[0]>where.bounds[0] || r[1]>where.bounds[1] || r[2]<where.bounds[2] || r[3]<where.bounds[3]) continue;
            Block block;
            block.source=source;
            block.source["processingSha256"]=std::string(64,'a');
            block.shapes={area(where.bounds),contour(where.bounds,"10")};
            layers.emplace(id,std::move(block));
        }
        return layers;
    });
    // A block that does not match the header of its source is refused.
    auto catalog=osea::Catalog::open(index);
    catalog.verifyDepths();
    for(const auto* id:{"PANGAEA.972152","PANGAEA.972153","gebco-2026-europe","de-bsh-north-50m"}) {
        auto& datum=catalog.metadata.at("hydrography").at(id).at("datum");
        const auto declared=std::exchange(datum,"other datum");
        bool refused=false;
        try { catalog.verifyDepths(); } catch(const std::exception&) { refused=true; }
        check(refused);
        datum=declared;
    }
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
