// Copyright (c) 2026 Mikhail Grushinskiy
#include "hydro_topology.hpp"
#include <atomic>
#include <new>
#include <thread>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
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
// The depths of a tile depend on that tile alone. Worker processes compute them
// and leave one file for each tile. The parent then writes the catalog in its
// own order, so the result does not depend on the number of workers.
struct Progress {
    std::atomic<size_t> next{0},cells{0},contours{0},areas{0},hits{0};
};
std::vector<std::string> missingDepths(const fs::path& index,const Json& rebuild) {
    std::set<std::string> replaced;
    for(const auto& id:rebuild) replaced.insert(id.get<std::string>());
    std::vector<std::string> tiles;
    const auto catalog=Json::parse(std::ifstream(index));
    for(const auto& tile:catalog.at("tiles")) {
        bool missing=!tile.contains("depth");
        if(!missing) {
            const auto& depth=tile.at("depth");
            if(depth.contains("sources")) {
                for(const auto& [id,datum]:depth.at("sources").items()) missing|=replaced.contains(id);
            } else missing=replaced.contains(depth.at("source").get<std::string>());
        }
        if(missing) tiles.push_back(tile.at("id").get<std::string>());
    }
    return tiles;
}
std::vector<Source> openSources(const Json& config) {
    std::vector<Source> sources;
    for(const auto& row:config.at("sources")) {
        const auto& m=row.at("metadata");
        check(m.at("redistribution")=="approved" && m.at("navigationSuitable")==false);
        Dataset ds(static_cast<GDALDataset*>(GDALOpenEx(row.at("path").get<std::string>().c_str(),
            m.contains("vector")?GDAL_OF_VECTOR:GDAL_OF_RASTER,nullptr,nullptr,nullptr)));
        check(ds && (m.contains("vector") ? ds->GetLayerCount()==1 :
            ds->GetRasterCount()==1 && ds->GetSpatialRef()));
        sources.push_back({std::move(ds),m,m.at("bounds").get<Box>()});
    }
    return sources;
}
Layers::mapped_type depths(const std::vector<Source>& sources,const std::string& id,const Json& config,Progress& progress) {
    const auto tile=osea::tileIdentity(id);
    Layers::mapped_type layers;
    Geometry remaining(rectangle(tile.bounds).clone());
    size_t hits=0;
    for(const auto& src:sources) {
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
            for(auto& s:block.shapes) (s.polygon?progress.areas:progress.contours)++;
            check(layers.emplace(src.meta.at("dataset").get<std::string>(),std::move(block)).second);
        }
        // Never join elevations across sources or interpolate through voids.
        if(masked && (!owned || owned->IsEmpty())) continue;
        remaining.reset(remaining->Difference(masked?owned.get():&footprint));
        check(bool(remaining));
        if(remaining->IsEmpty()) break;
    }
    progress.hits+=hits;
    if(!layers.empty()) ++progress.cells;
    return layers;
}
void work(const Json& config,const std::vector<std::string>& tiles,const fs::path& dir,Progress& progress) {
    GDALAllRegister();
    GDALSetCacheMax64(128ull<<20);
    const auto sources=openSources(config);
    for(size_t i;(i=progress.next++)<tiles.size();) {
        Bytes pack;
        for(const auto& [id,block]:depths(sources,tiles[i],config,progress)) {
            const auto bytes=encode(block);
            varint(pack,bytes.size());
            pack.insert(pack.end(),bytes.begin(),bytes.end());
        }
        save(dir/tiles[i],{reinterpret_cast<const char*>(pack.data()),pack.size()});
    }
}
Layers::mapped_type finished(const fs::path& path) {
    std::ifstream in(path,std::ios::binary);
    check(in.is_open());
    const Bytes pack(std::istreambuf_iterator<char>(in),{});
    in.close();
    fs::remove(path);
    Layers::mapped_type layers;
    for(Cursor cursor{pack};cursor.pos<pack.size();) {
        const auto size=cursor.number(pack.size());
        check(size<=pack.size()-cursor.pos);
        const auto start=pack.begin()+cursor.pos;
        auto block=decode(Bytes(start,start+size));
        cursor.pos+=size;
        const auto id=block.source.at("dataset").get<std::string>();
        check(layers.emplace(id,std::move(block)).second);
    }
    return layers;
}
}
int main(int argc,char** argv) try {
    if(argc==5 && std::string_view(argv[1])=="--replay-models") {
        replayExistingModels(argv[2], argv[3], argv[4]);
        return 0;
    }
    if(argc!=2) throw std::runtime_error("usage: osea-bathymetry catalog.json < validated-inputs");
    const auto config=Json::parse(std::cin);
    const auto tiles=missingDepths(argv[1],config.value("rebuild",Json::array()));
    char name[]="/tmp/osea-depth-XXXXXX";
    check(mkdtemp(name)!=nullptr);
    const std::unique_ptr<char,void(*)(char*)> dir(name,[](char* path) {
        std::error_code ignored;
        fs::remove_all(path,ignored);
    });
    void* memory=mmap(nullptr,sizeof(Progress),PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    check(memory!=MAP_FAILED);
    auto& progress=*new(memory) Progress;
    // Processes, because GDAL handles cannot be shared between threads.
    const auto cores=std::max(1u,std::thread::hardware_concurrency());
    const auto count=std::min(tiles.size(),config.value("workers",size_t(cores)));
    check(count || tiles.empty());
    std::cout.flush();
    size_t running=0;
    bool failed=false;
    for(;running<count;++running) {
        const auto pid=fork();
        if(pid<0) { failed=true; break; }
        if(pid) continue;
        int status=1;
        try {
            work(config,tiles,name,progress);
            status=0;
        } catch(const std::exception& e) {
            std::cerr<<e.what()<<'\n';
        }
        std::cerr.flush();
        _exit(status);
    }
    if(failed) progress.next=tiles.size();
    while(running) {
        int status=0;
        if(wait(&status)<0) {
            check(errno==EINTR);
            continue;
        }
        --running;
        if(status) {
            failed=true;
            progress.next=tiles.size();
        }
    }
    if(failed) throw std::runtime_error("A depth worker failed");
    attachTiles(argv[1],[&](const std::string& id) { return finished(fs::path(name)/id); },
                nullptr,config.value("rebuild",Json::array()));
    std::cout<<Json{{"cacheHits",progress.hits.load()},{"tiles",progress.cells.load()},
                    {"contours",progress.contours.load()},{"areas",progress.areas.load()}}<<'\n';
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
