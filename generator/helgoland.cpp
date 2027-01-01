// Copyright (c) 2026 Mikhail Grushinskiy
#include "hydro_attach.hpp"
namespace {
constexpr auto sha="3979daa7f27f9d303a8cd4aa368c78e7f90c291a8584ba2993740a72639bfea2";
constexpr auto syltSha="ce7afa55fb21ad10c131efb714e574ac2b8725939af57c465df1c9c7ec90458c";
using Cells=std::map<std::string,Block>;
void attach(const fs::path& path,Cells& cells) {
    Layers layers;
    for(auto& [tile,block]:cells) {
        const auto id=block.source.at("sha256")==sha ? "PANGAEA.972152" : "PANGAEA.972153";
        layers[tile].emplace(id,std::move(block));
    }
    attach(path,layers);
}
void verify(const char* file,bool sylt) {
    std::ifstream f(file,std::ios::binary|std::ios::ate);
    check(f && f.tellg()==(sylt?56227292:4538912));
    f.seekg(0);
    Bytes bytes(std::istreambuf_iterator<char>(f),{});
    check(digest(bytes)==(sylt?syltSha:sha));

}
}
Block convert(const char* file,bool sylt) {
    verify(file,sylt);
    GDALAllRegister();
    std::unique_ptr<GDALDataset> ds(static_cast<GDALDataset*>(GDALOpen(file,GA_ReadOnly)));
    check(ds && ds->GetRasterCount()==1);
    OGRSpatialReference projected,wgs;
    check(projected.importFromEPSG(32632)==OGRERR_NONE && wgs.importFromEPSG(4326)==OGRERR_NONE);
    check(ds->GetSpatialRef() && projected.IsSame(ds->GetSpatialRef()));
    wgs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    std::unique_ptr<OGRCoordinateTransformation> transform(OGRCreateCoordinateTransformation(&projected,&wgs));
    auto driver=GetGDALDriverManager()->GetDriverByName("Memory");
    if(!driver) driver=GetGDALDriverManager()->GetDriverByName("MEM");
    check(driver && transform);
    std::unique_ptr<GDALDataset> target(driver->Create("",0,0,0,GDT_Unknown,nullptr));
    check(bool(target));
    auto layer=target->CreateLayer("contours",&projected,wkbLineString,nullptr);
    OGRFieldDefn level("level",OFTReal);
    check(layer && layer->CreateField(&level)==OGRERR_NONE);
    auto band=ds->GetRasterBand(1);
    int hasNoData=0;
    double missing=band->GetNoDataValue(&hasNoData);
    check(hasNoData);
    check(GDALContourGenerate(band,1,0,0,nullptr,true,missing,layer,-1,0,nullptr,nullptr)==CE_None);
    Block block;
    block.source={{"source","Keller, Mohrmann, Stauffer and Baban (2025), PANGAEA.972152"},
        {"survey","HE622, 2023-06-06 to 2023-06-20"},{"datum","MSL"},{"factor",1},{"units","m"},
        {"kind","interpolated"},{"quality","processed multibeam grid, 2 m, accuracy unknown"},
        {"license","https://creativecommons.org/licenses/by/4.0/"},{"sha256",sha},
        {"url","https://download.pangaea.de/dataset/972152/files/HE622_MBES_TiefeRinne_2m.tif"},
        {"doi","https://doi.org/10.1594/PANGAEA.972152"},{"published","2025-01-06"},
        {"changes","1 m contours, elevation negated, EPSG:32632 to WGS84 E7"},
        {"restrictions","Historical grid-derived contours. Not for navigation."}};
    if (sylt) {
        block.source["source"]="Keller, Mohrmann, Stauffer and Baban (2025), PANGAEA.972153";
        block.source["survey"]="HE622, 2023-06-14 to 2023-06-15";
        block.source["quality"]="processed multibeam grid, 0.5 m, accuracy unknown";
        block.source["sha256"]=syltSha;
        block.source["url"]="https://download.pangaea.de/dataset/972153/files/HE622_MBES_Sylt_50cm.tif";
        block.source["doi"]="https://doi.org/10.1594/PANGAEA.972153";
        block.source["published"]="2025";
        block.source["changes"]="1 m contours, elevation negated, EPSG:32632 to WGS84 E7, split at 8 E";
    }
    size_t vertices=0;
    for(auto&& feature:*layer) {
        auto g=dynamic_cast<OGRLineString*>(feature->GetGeometryRef());
        check(g && g->transform(transform.get())==OGRERR_NONE);
        int depth=-feature->GetFieldAsInteger(0);
        check(sylt ? depth>=16 && depth<=24 : depth>=44 && depth<=61);
        Path path;
        for(auto&& p:*g) {
            check(p.getX()>7.75 && (sylt ? p.getX()<8.25 && p.getY()>55 && p.getY()<55.25
                                         : p.getX()<8 && p.getY()>54 && p.getY()<54.25));
            Vertex v{int(std::round(p.getX()*1e7)),int(std::round(p.getY()*1e7))};
            if(path.empty() || v!=path.back()) path.push_back(v);
        }
        if(path.size()<2) continue;
        vertices+=path.size();
        Shape s;
        s.attributes={{"layer","DEPCNT"},{"VALDCO",std::to_string(depth)},{"SCAMIN","65000"}};
        s.paths.push_back(std::move(path));
        block.shapes.push_back(std::move(s));
    }
    check(vertices>0);
    return block;
}

int main(int argc,char**argv) try {
    const bool preview=argc==5 && std::string_view(argv[2])=="--preview";
    const bool attachBoth=preview || (argc==5 && std::string_view(argv[2])=="--attach");
    if(argc!=3 && !attachBoth)
        throw std::runtime_error("usage: osea-helgoland HE622.tif (destination.oh7 | [--attach|--preview] catalog.json Sylt.tif)");
    auto block=convert(argv[1],false);
    if (attachBoth) {
        Cells cells;
        cells["b4_77500000_540000000.osea"]=std::move(block);
        auto sylt=convert(argv[4],true);
        auto& west=cells["b4_77500000_550000000.osea"];
        auto& east=cells["b4_80000000_550000000.osea"];
        west.source=east.source=sylt.source;
        for(const auto& s:sylt.shapes) {
            const auto& path=s.paths.front();
            constexpr int edge=80000000;
            bool right=path.front()[0]>=edge;
            Path part{path.front()};
            auto emit=[&] {
                if(part.size()>1) (right?east:west).shapes.push_back({s.attributes,{part},false});
            };
            for(size_t i=1;i<path.size();++i) {
                auto a=path[i-1],b=path[i];
                if ((b[0]>=edge)!=right) {
                    // Compute the shared E7 node once for both independent cells.
                    const double t=double(edge-a[0])/(b[0]-a[0]);
                    Vertex node{edge,int(std::lround(a[1]+t*(b[1]-a[1])))};
                    if (node!=part.back()) part.push_back(node);
                    emit();
                    part={node};
                    right=!right;
                }
                if(b!=part.back()) part.push_back(b);
            }
            emit();
        }
        check(!east.shapes.empty() && !west.shapes.empty());
        // Small, nearby isolines often share every attribute. Preserve
        // disjoint paths and vertices, but store one feature per group.
        for (auto* cell:{&west,&east}) {
            std::map<std::array<int,3>,size_t> current;
            std::vector<Shape> groups;
            for (auto& shape:cell->shapes) {
                const auto xy=shape.paths.front().front();
                auto& n=current[{xy[0]/10000,xy[1]/10000,
                    std::stoi(shape.attributes.at("VALDCO").get<std::string>())}];
                if(!n || groups[n-1].paths.size()>=256) {
                    groups.push_back({shape.attributes,{},false});
                    n=groups.size();
                }
                groups[n-1].paths.push_back(std::move(shape.paths.front()));
            }
            cell->shapes=std::move(groups);
        }
        if (preview) {
            // A PR can compare a progressive snapshot before the North Sea
            // region arrives. Exercise both conversions but never emit a
            // partial HE622 set or excuse a missing band for a present cell.
            const auto catalog=Json::parse(std::ifstream(argv[3]));
            if (catalog.at("progress").at("complete")==false) {
                const auto& regions=catalog.at("sourceRegions");
                check(regions.is_object());
                bool pending=false;
                for (const auto& [tile,cell]:cells) {
                    if (regions.contains(tile.substr(3))) continue;
                    std::cerr<<"::warning::HE622 preview awaiting source cell "<<tile.substr(3)<<'\n';
                    pending=true;
                }
                if (pending) {
                    for (const auto& entry:cells) check(decode(encode(entry.second))==entry.second);
                    std::cerr<<"Comparing geography only until all HE622 cells are available\n";
                    return 0;
                }
            }
        }
        attach(argv[3],cells);
        return 0;
    }
    size_t vertices=0;
    for(auto& s:block.shapes) vertices+=s.paths.front().size();
    auto bytes=encode(block);
    check(decode(bytes)==block);
    std::ofstream file(argv[2],std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    file.close();
    check(bool(file));
    std::cout<<Json{{"contours",block.shapes.size()},{"vertices",vertices},{"bytes",bytes.size()}}<<'\n';
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
