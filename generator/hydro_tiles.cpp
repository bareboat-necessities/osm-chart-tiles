// Copyright (c) 2026 Mikhail Grushinskiy
// Repartition private normalized blocks without touching geographic packs.
#include <osea/hydro.hpp>
#include <osea/reader.hpp>
#include <openssl/evp.h>
#include <ogr_geometry.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>

namespace fs = std::filesystem;
using namespace osea::hydro;
namespace {
using Key = std::array<int,2>;
constexpr int step=2500000;
Key cell(int x,int y) {
    return {int(std::floor(double(x)/step))*step,int(std::floor(double(y)/step))*step};
}
std::string sha(const Bytes& b) {
    unsigned char result[32];
    check(EVP_Digest(b.data(),b.size(),result,nullptr,EVP_sha256(),nullptr)==1);
    std::string text;
    for (unsigned char v : result) {
        text+="0123456789abcdef"[v>>4];
        text+="0123456789abcdef"[v&15];
    }
    return text;
}
void append(const OGRGeometry& g,const Shape& source,Block& out) {
    if (g.IsEmpty()) return;
    if (auto c=dynamic_cast<const OGRGeometryCollection*>(&g)) {
        for (auto part : *c) append(*part,source,out);
        return;
    }
    if (g.getDimension()!=(source.polygon?2:1)) return;
    auto& s=out.shapes.emplace_back();
    s.polygon=source.polygon;
    s.attributes=source.attributes;
    auto path=[&](const OGRLineString& l) {
        auto& p=s.paths.emplace_back();
        for (auto&& pt : l) {
            Vertex v{int(std::round(pt.getX())),int(std::round(pt.getY()))};
            if (p.empty() || p.back()!=v) p.push_back(v);
        }
        validatePath(p,s.polygon);
    };
    if (s.polygon) {
        for (auto r : dynamic_cast<const OGRPolygon&>(g)) path(*r);
    } else path(dynamic_cast<const OGRLineString&>(g));
}
void split(const Shape& s,std::map<Key,Block>& parts,const std::set<Key>& wanted) {
    if (!s.polygon && s.paths.size()>1) {
        for(const auto& path:s.paths) split(Shape{s.attributes,{path},false},parts,wanted);
        return;
    }
    OGRPolygon area;
    OGRLineString line;
    for (auto& path : s.paths) {
        OGRLinearRing ring;
        for (auto [x,y] : path) {
            if (s.polygon) ring.addPoint(x,y);
            else line.addPoint(x,y);
        }
        if (s.polygon) area.addRing(&ring);
    }
    const OGRGeometry& g=s.polygon ? static_cast<const OGRGeometry&>(area) : line;
    OGREnvelope e;
    g.getEnvelope(&e);
    auto lo=cell(e.MinX,e.MinY), hi=cell(e.MaxX,e.MaxY);
    if (lo==hi) {
        if (wanted.contains(lo)) parts[lo].shapes.push_back(s);
        return;
    }
    for (auto key : wanted) {
        auto [x,y]=key;
        if (x>e.MaxX || y>e.MaxY || x+step<=e.MinX || y+step<=e.MinY) continue;
        OGRLinearRing r;
        r.addPoint(x,y); r.addPoint(x+step,y); r.addPoint(x+step,y+step); r.addPoint(x,y+step); r.closeRings();
        OGRPolygon tile;
        tile.addRing(&r);
        std::unique_ptr<OGRGeometry> clipped(g.Intersection(&tile));
        check(bool(clipped));
        append(*clipped,s,parts[key]);
    }
}
}
int main(int argc,char** argv) try {
    const bool supplementsOnly=argc==5 && std::string_view(argv[4])=="--supplements-only";
    if (argc!=4 && !supplementsOnly)
        throw std::runtime_error("usage: osea-hydro-tiles normalized catalog.json new-private-directory [--supplements-only]");
    std::vector<fs::path> files;
    for (auto& f : fs::directory_iterator(argv[1]))
        if (f.path().extension()==".oh7") files.push_back(f.path());
    std::sort(files.begin(),files.end());
    auto input=fs::path(argv[2]), dest=fs::path(argv[3]);
    check(!files.empty() && fs::create_directory(dest));
    auto catalog=osea::Catalog::open(input);
    std::set<Key> wanted;
    for (auto& tile : catalog.tiles)
        if (tile.band==4) wanted.insert({int(tile.bounds[0]*1e7),int(tile.bounds[1]*1e7)});
    std::map<Key,Bytes> packs;
    std::map<Key,std::pair<std::string,std::string>> origins;
    for (auto& file : files) {
        std::ifstream in(file,std::ios::binary);
        check(in.good() && fs::file_size(file)<=(34u<<20));
        auto block=decode(Bytes(std::istreambuf_iterator<char>(in),{}));
        const bool germanPoints=block.source.value("dataset","")=="PANGAEA.898407";
        if (germanPoints) {
            check(block.source.value("country","")=="DE" &&
                  block.shapes.empty() && !block.points.empty());
#ifndef OSEA_GERMAN_SOUNDINGS
            continue; // Also ignore blocks left behind by an enabled build.
#endif
        }
        std::map<Key,Block> parts;
        for (auto p : block.points) {
            auto key=cell(p[0],p[1]);
            if (wanted.contains(key)) parts[key].points.push_back(p);
        }
        for (auto& s : block.shapes) split(s,parts,wanted);
        for (auto& [key,part] : parts) {
            if (part.points.empty() && part.shapes.empty()) continue;
            if (germanPoints) check(part.points.size()==block.points.size());
            part.source=block.source;
            // A chart datum and a research grid must never be blended.
            std::pair<std::string,std::string> origin{part.source.at("datum"),germanPoints ? "PANGAEA.898407" : part.source.at("source").get<std::string>()};
            auto [it,added]=origins.emplace(key,origin);
            check(added || it->second==origin);
            auto b=encode(part);
            auto& pack=packs[key];
            varint(pack,b.size());
            pack.insert(pack.end(),b.begin(),b.end());
            check(pack.size()<=128u<<20);
        }
    }
    auto j=Json::parse(std::ifstream(input));
    // Local overlays can build on a released catalog containing a public
    // supplement. Preserve independent cells and reject silent replacement.
    std::set<std::string> inherited;
    for (auto& r : j.at("tiles")) {
        auto tile=osea::tileIdentity(r.at("id"));
        if (tile.band!=4) continue;
        auto it=packs.find({int(tile.bounds[0]*1e7),int(tile.bounds[1]*1e7)});
        if (r.contains("depth")) {
            check(it==packs.end());
            const auto& d=r.at("depth");
            const auto hash=d.at("sha256").get<std::string>();
            auto name=hash+".depth.pack";
            if (inherited.insert(name).second) {
                auto file=input.parent_path()/name;
                check(fs::file_size(file)==d.at("bytes").get<std::uint64_t>());
                std::ifstream in(file,std::ios::binary);
                check(in.good() && sha(Bytes(std::istreambuf_iterator<char>(in),{}))==hash);
                fs::copy_file(file,dest/name);
            }
            continue;
        }
        if (it==packs.end()) continue;
        auto& data=it->second;
        auto hash=sha(data);
        std::ofstream out(dest/(hash+".depth.pack"),std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()),data.size());
        out.close();
        check(bool(out));
        const auto& origin=origins.at(it->first);
        const bool grid=origin.second.ends_with("PANGAEA.972152");
        check((grid && origin.first=="MSL") || origin.second=="Rijkswaterstaat" || origin.second=="PANGAEA.898407");
        r["depth"]={{"sha256",hash},{"bytes",data.size()},{"datum",origin.first},
                    {"source",grid ? "PANGAEA.972152" : origin.second=="PANGAEA.898407" ? "PANGAEA.898407" : "RWS"}};
    }
    check(!packs.empty());
    if (!supplementsOnly)
        for (auto& [name,asset] : j.at("assets").items()) fs::copy_file(input.parent_path()/name,dest/name);
    j.erase("generation");
    j["localEvaluation"]=true;
    std::ofstream out(dest/"candidate.json");
    out<<j.dump()<<'\n';
    out.close();
    check(bool(out));
    osea::Catalog::open(dest/"candidate.json");
    fs::rename(dest/"candidate.json",dest/"catalog.json");
    std::cout<<packs.size()<<" private depth packs\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
