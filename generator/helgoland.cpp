// Keller et al., PANGAEA.972152. Historical MSL contours, never soundings.
#include <osea/hydro.hpp>
#include <osea/reader.hpp>
#include <filesystem>
#include <span>
#include <gdal_alg.h>
#include <gdal_priv.h>
#include <ogrsf_frmts.h>
#include <openssl/evp.h>
#include <fstream>
#include <iostream>
#include <memory>
using namespace osea::hydro;
namespace {
constexpr auto sha="3979daa7f27f9d303a8cd4aa368c78e7f90c291a8584ba2993740a72639bfea2";
std::string digest(std::span<const std::uint8_t> bytes) {
    unsigned char hash[32];
    check(EVP_Digest(bytes.data(),bytes.size(),hash,nullptr,EVP_sha256(),nullptr)==1);
    std::string text;
    for (auto b:hash) {
        text+="0123456789abcdef"[b>>4];
        text+="0123456789abcdef"[b&15];
    }
    return text;
}
std::string digest(const std::string& bytes) {
    return digest({reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()});
}
namespace fs = std::filesystem;
void save(const fs::path& path, const std::string& data) {
    std::ofstream out(path,std::ios::binary);
    out.write(data.data(),data.size());
    out.close();
    check(bool(out));
}
// Only the checksummed HE622 raster can enter this path. Never ingest
// externally supplied OH6 payloads or copy private evaluation references.
void attach(const fs::path& index, const Bytes& block, const Json& credit) {
    osea::Catalog::open(index);
    auto catalog=Json::parse(std::ifstream(index));
    check(!catalog.contains("localEvaluation") && !catalog.contains("hydrography"));
    auto generation=catalog.at("generation");
    catalog.erase("generation");
    check(generation==digest(catalog.dump()+"\n"));
    Bytes pack;
    varint(pack,block.size());
    pack.insert(pack.end(),block.begin(),block.end());
    const auto hash=digest(pack);
    bool found=false;
    for (auto& tile:catalog.at("tiles")) {
        check(!tile.contains("depth"));
        if (tile.at("id")!="b4_77500000_540000000.osea") continue;
        check(!found);
        tile["depth"]={{"bytes",pack.size()},{"sha256",hash},{"source","PANGAEA.972152"},{"datum","MSL"}};
        found=true;
    }
    check(found);
    catalog["hydrography"]={{"PANGAEA.972152",credit}};
    catalog["generation"]=digest(catalog.dump()+"\n");
    const auto text=catalog.dump()+"\n";
    auto dir=index.parent_path();
    save(dir/(hash+".depth.pack"),{reinterpret_cast<const char*>(pack.data()),pack.size()});
    save(dir/(digest(text)+".catalog.json"),text);
    const auto incoming=dir/"helgoland.candidate";
    save(incoming,text);
    osea::Catalog::open(incoming);
    fs::rename(incoming,index);
}
void verify(const char* file) {
    std::ifstream f(file,std::ios::binary|std::ios::ate);
    check(f && f.tellg()==4538912);
    f.seekg(0);
    Bytes bytes(std::istreambuf_iterator<char>(f),{});
    check(digest(bytes)==sha);

}
}
int main(int argc,char**argv) try {
    const bool publishCandidate=argc==4 && std::string_view(argv[2])=="--attach";
    if(argc!=3 && !publishCandidate)
        throw std::runtime_error("usage: osea-helgoland HE622.tif (destination.oh6 | --attach catalog.json)");
    verify(argv[1]);
    GDALAllRegister();
    std::unique_ptr<GDALDataset> ds(static_cast<GDALDataset*>(GDALOpen(argv[1],GA_ReadOnly)));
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
    size_t vertices=0;
    for(auto&& feature:*layer) {
        auto g=dynamic_cast<OGRLineString*>(feature->GetGeometryRef());
        check(g && g->transform(transform.get())==OGRERR_NONE);
        int depth=-feature->GetFieldAsInteger(0);
        check(depth>=44 && depth<=61);
        Path path;
        for(auto&& p:*g) {
            check(p.getX()>7.75 && p.getX()<8 && p.getY()>54 && p.getY()<54.25);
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
    auto bytes=encode(block);
    check(decode(bytes)==block);
    if (publishCandidate) {
        attach(argv[3],bytes,block.source);
        return 0;
    }
    std::ofstream file(argv[2],std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    file.close();
    check(bool(file));
    std::cout<<Json{{"contours",block.shapes.size()},{"vertices",vertices},{"bytes",bytes.size()}}<<'\n';
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
