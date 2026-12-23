#include "hydro_topology.hpp"
namespace {
// Key only on the grid, options, tile and clipped ownership. No PBF revision
// participates. A corrupt cache entry fails closed, including an empty block.
Block cachedWindow(const Source& src,const osea::Tile& tile,const OGRGeometry& clip,
                   const Json& config,size_t& hits,Geometry* owned) {
    Bytes wkb(clip.WkbSize());
    check(clip.exportToWkb(wkbNDR,wkb.data())==OGRERR_NONE);
    const auto key=digest(tile.id+src.meta.at("processingSha256").get<std::string>()+
                          GDALVersionInfo("RELEASE_NAME")+digest(wkb));
    fs::path cache=config.at("cache").get<std::string>();
    fs::create_directories(cache);
    const auto path=cache/key;
    if(!config.at("refresh").get<bool>() && fs::exists(path)) {
        check(fs::file_size(path)>64 && fs::file_size(path)<(34ull<<20));
        std::ifstream f(path,std::ios::binary);
        std::string hash(64,' ');
        check(bool(f.read(hash.data(),64)));
        Bytes raw(std::istreambuf_iterator<char>(f),{});
        check(digest(raw)==hash);
        auto block=decode(raw);
        check(block.source==src.meta && block.points.empty());
        for(auto& shape:block.shapes)
            check(shape.attributes.at("layer")==(shape.polygon?"DEPARE":"DEPCNT"));
        if(owned) {
            auto grid=sampleGrid(src,tile.bounds,clip,tile.band);
            if(grid) *owned=validCoverage(grid->GetRasterBand(1),clip);
        }
        ++hits;
        return block;
    }
    auto block=src.meta.contains("vector") ? isolines(src,clip,tile.band) :
        window(src,tile.bounds,clip,tile.band,config,owned);
    auto raw=encode(block);
    auto tmp=path.string()+".partial";
    save(tmp,digest(raw)+std::string(reinterpret_cast<const char*>(raw.data()),raw.size()));
    fs::rename(tmp,path);
    return block;
}
}
int main(int argc,char** argv) try {
    if(argc==5 && std::string_view(argv[1])=="--replay-models") {
        replayExistingModels(argv[2], argv[3], argv[4]);
        return 0;
    }
    if(argc!=2) throw std::runtime_error("usage: osea-bathymetry catalog.json < validated-inputs");
    GDALAllRegister();
    GDALSetCacheMax64(128ull<<20);
    auto config=Json::parse(std::cin);
    std::vector<Source> sources;
    for(auto& row:config.at("sources")) {
        auto& m=row.at("metadata");
        check(m.at("redistribution")=="approved" && m.at("navigationSuitable")==false);
        Dataset ds(static_cast<GDALDataset*>(GDALOpenEx(row.at("path").get<std::string>().c_str(),
            m.contains("vector")?GDAL_OF_VECTOR:GDAL_OF_RASTER,nullptr,nullptr,nullptr)));
        check(ds && (m.contains("vector") ? ds->GetLayerCount()==1 :
            ds->GetRasterCount()==1 && ds->GetSpatialRef()));
        sources.push_back({std::move(ds),m,m.at("bounds").get<Box>()});
    }
    size_t cells=0;
    size_t contours=0,areas=0,hits=0;
    attachTiles(argv[1],[&](const std::string& id) {
        const auto tile=osea::tileIdentity(id);
        Layers::mapped_type layers;
        Geometry remaining(rectangle(tile.bounds).clone());
        for(auto& src:sources) {
            if(src.meta.at("bands").at(tile.band-1).empty()) continue;
            auto footprint=rectangle(src.bounds);
            if(!remaining->Intersects(&footprint)) continue;
            Geometry clip(remaining->Intersection(&footprint));
            check(bool(clip));
            if(clip->getDimension()<2 || clip->IsEmpty()) continue;
            const bool masked=src.meta.value("validFootprint",false);
            Geometry owned;
            auto block=cachedWindow(src,tile,*clip,config,hits,masked?&owned:nullptr);
            validateTopology(block);
            if(!block.shapes.empty()) {
                for(auto& s:block.shapes) (s.polygon?areas:contours)++;
                check(layers.emplace(src.meta.at("dataset").get<std::string>(),std::move(block)).second);
            }
            // Never join elevations across sources or interpolate through voids.
            if(masked && (!owned || owned->IsEmpty())) continue;
            remaining.reset(remaining->Difference(masked?owned.get():&footprint));
            check(bool(remaining));
            if(remaining->IsEmpty()) break;
        }
        if(!layers.empty()) ++cells;
        return layers;
    },nullptr,config.value("rebuild",Json::array()));
    std::cout<<Json{{"cacheHits",hits},{"tiles",cells},{"contours",contours},{"areas",areas}}<<'\n';
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
