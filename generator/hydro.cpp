// Copyright (c) 2026 Mikhail Grushinskiy
// Offline S-57 engineering import. Never publishes source data.
#include <osea/hydro.hpp>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>
#include <filesystem>
#include <fstream>
#include <iostream>
using namespace osea::hydro;
namespace fs = std::filesystem;
namespace {
Json fields(OGRFeature& f) {
    Json j=Json::object();
    for (int i=0;i<f.GetFieldCount();++i)
        if (f.IsFieldSetAndNotNull(i)) j[f.GetFieldDefnRef(i)->GetNameRef()]=f.GetFieldAsString(i);
    return j;
}
int scaled(double x, int factor) {
    check(std::isfinite(x) && std::abs(x*factor)<=INT32_MAX && std::abs(x*factor-std::round(x*factor))<1e-5);
    return int(std::round(x*factor));
}
Path line(const OGRLineString& l) {
    Path path;
    for (auto&& p : l) {
        Vertex v{scaled(p.getX(),10000000),scaled(p.getY(),10000000)};
        if (path.empty() || path.back()!=v) path.push_back(v);
    }
    return path;
}
void shape(Block& b, const OGRGeometry& g, const Json& attrs) {
    if (auto collection=dynamic_cast<const OGRGeometryCollection*>(&g)) {
        for (auto child : *collection) shape(b,*child,attrs);
    } else if (auto polygon=dynamic_cast<const OGRPolygon*>(&g)) {
        Shape s{attrs,{},true};
        for (auto ring : *polygon) s.paths.push_back(line(*ring));
        b.shapes.push_back(std::move(s));
    } else if (auto path=dynamic_cast<const OGRLineString*>(&g)) {
        b.shapes.push_back({attrs,{line(*path)},false});
    } else throw std::runtime_error("unexpected hydrographic geometry");
}
std::uint64_t morton(Point p) {
    std::uint64_t key=0;
    for (unsigned i=0;i<32;++i)
        for (unsigned j=0;j<2;++j)
            key |= std::uint64_t(((std::uint32_t(p[j])^0x80000000u)>>i)&1) << (2*i+j);
    return key;
}
}
int main(int argc,char** argv) try {
    if (argc!=3) throw std::runtime_error("usage: osea-hydro RWS-unpacked-directory private-output");
    GDALAllRegister();
    std::vector<fs::path> files;
    for (auto& f : fs::recursive_directory_iterator(argv[1]))
        if (f.path().extension()==".000") files.push_back(f.path());
    std::sort(files.begin(),files.end());
    check(!files.empty());
    fs::create_directories(argv[2]);
    std::uint64_t points=0,bytes=0,original=0,areas=0,contours=0,geometry=0;
    for (auto& file : files) {
        const char* drivers[]={"S57",nullptr};
        const char* options[]={"UPDATES=APPLY","SPLIT_MULTIPOINT=OFF",nullptr};
        std::unique_ptr<GDALDataset> ds(static_cast<GDALDataset*>(GDALOpenEx(file.string().c_str(),GDAL_OF_VECTOR,drivers,options,nullptr)));
        check(ds && ds->GetLayerByName("DSID"));
        std::unique_ptr<OGRFeature> id(ds->GetLayerByName("DSID")->GetNextFeature());
        check(bool(id));
        int factor=id->GetFieldAsInteger("DSPM_SOMF");
        check(id->GetFieldAsInteger("DSPM_DUNI")==1);
        Json source={{"source","Rijkswaterstaat"},{"cell",file.stem().string()},{"dsid",fields(*id)},
                     {"datum","S57-SDAT-"+std::to_string(id->GetFieldAsInteger("DSPM_SDAT"))},
                     {"quality","unknown"},{"survey","unknown"},{"factor",factor},{"units","m"},
                     {"kind","charted"},{"restrictions","local evaluation only, redistribution unverified"}};
        unsigned index=0;
        auto save=[&](Block& block) {
            auto data=encode(block);
            check(decode(data)==block);
            auto name=file.stem().string()+"-"+std::to_string(index++)+".oh7";
            std::ofstream out(fs::path(argv[2])/name,std::ios::binary);
            out.write(reinterpret_cast<const char*>(data.data()),data.size());
            out.close();
            check(bool(out));
            return data.size();
        };
        std::map<std::string,Block> groups;
        // Bucket complete paths, never split or simplify features for compression.
        // Nearby contours can then share directed edges with area rings.
        struct Group { Block block; std::size_t vertices{}; };
        std::map<Vertex,Group> topology;
        for (auto layer : {"SOUNDG","DEPARE","DEPCNT","DRGARE","M_QUAL","M_SREL","M_COVR","UNSARE"}) {
            auto l=ds->GetLayerByName(layer);
            if (!l) continue;
            for (auto&& feature : *l) {
                auto g=feature->GetGeometryRef();
                if (!g || g->IsEmpty()) continue;
                Json attrs=fields(*feature);
                attrs["layer"]=layer;
                if (std::string_view(layer)=="SOUNDG") {
                    auto mp=dynamic_cast<const OGRMultiPoint*>(g);
                    check(mp && mp->Is3D());
                    auto& block=groups[attrs.dump()];
                    block.source=source;
                    block.source["attributes"]=attrs;
                    for (auto p : *mp)
                        block.points.push_back({scaled(p->getX(),10000000),scaled(p->getY(),10000000),scaled(p->getZ(),factor)});
                } else {
                    Block featureShapes;
                    shape(featureShapes,*g,attrs);
                    areas+=attrs["layer"]=="DEPARE";
                    contours+=attrs["layer"]=="DEPCNT";
                    for (auto& featureShape : featureShapes.shapes) {
                        check(!featureShape.paths.empty() && !featureShape.paths.front().empty());
                        auto [x,y]=featureShape.paths.front().front();
                        auto& group=topology[{x/500000,y/500000}];
                        auto& block=group.block;
                        size_t vertices=0;
                        for (const auto& ring : featureShape.paths) vertices+=ring.size();
                        if (!block.shapes.empty() && (group.vertices+vertices>250000 || block.shapes.size()>=8192)) {
                            geometry+=save(block);
                            block.shapes.clear();
                            group.vertices=0;
                        }
                        if (block.shapes.empty()) block.source=source;
                        block.shapes.push_back(std::move(featureShape));
                        group.vertices+=vertices;
                    }
                }
            }
        }
        for (auto& [key,group] : topology) geometry+=save(group.block);
        for (auto& [key,block] : groups) {
            original+=encode(block).size();
            std::sort(block.points.begin(),block.points.end(),[](auto a,auto b){
                return std::pair{morton(a),a}<std::pair{morton(b),b};
            });
            points+=block.points.size();
            bytes+=save(block);
        }
    }
    std::cout<<Json{{"cells",files.size()},{"soundings",points},{"sourceOrderBytes",original},
                     {"mortonBytes",bytes},{"areas",areas},{"contours",contours},{"geometryBytes",geometry}}<<'\n';
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
