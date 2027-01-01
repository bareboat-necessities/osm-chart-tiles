// Copyright (c) 2026 Mikhail Grushinskiy
// Non-navigational research only. This executable deliberately has no chart writer.
#include <osea/hydro.hpp>
#include <openssl/evp.h>
#include <filesystem>
#include <fstream>
#include <iostream>
using namespace osea::hydro;
namespace {
struct Layer { std::string name, sha; };
const Layer layers[]{
    {"DEPARE","a24c8ccac131250c3a453f664e1302485b68b5c04e69cb73a42a87b2dacdc486"},
    {"DEPCNT","115659a7220bdd8f1fc14b687a2807ccc56fc4f1a4961db911c63bdbf04fdd55"},
    {"SOUNDG","34e6ba612e07c75cef91825f96105b737012817038a2c7ae4809f6643a565ad8"}};
struct Survey {
    Block topology;
    std::map<std::string,std::vector<Block>> groups;
    size_t areas{}, contours{}, vertices{}, samples{};
};
size_t measure(const Block& b) {
    auto data=encode(b);
    check(decode(data)==b);
    return data.size();
}
Vertex position(const Json& c) {
    check(c.size()==2);
    return {int(std::lround(c.at(0).get<double>()*1e7)),int(std::lround(c.at(1).get<double>()*1e7))};
}
Path line(const Json& coordinates) {
    Path path;
    for (auto& c:coordinates) {
        auto p=position(c);
        check(std::abs(c.at(0).get<double>()*1e7-p[0])<1e-4 &&
              std::abs(c.at(1).get<double>()*1e7-p[1])<1e-4);
        if (path.empty() || path.back()!=p) path.push_back(p);
    }
    return path;
}
void verify(const std::filesystem::path& file,const std::string& expected) {
    check(std::filesystem::file_size(file)<(100u<<20));
    std::ifstream in(file,std::ios::binary);
    Bytes data(std::istreambuf_iterator<char>(in),{});
    unsigned char hash[32];
    check(EVP_Digest(data.data(),data.size(),hash,nullptr,EVP_sha256(),nullptr)==1);
    std::string hex;
    for(auto b:hash) for(auto n:{b>>4,b&15}) hex+="0123456789abcdef"[n];
    check(hex==expected);
}
}
int main(int argc,char** argv) try {
    if (argc!=2) throw std::runtime_error("usage: osea-bsh-benchmark archive-directory");
    std::map<std::string,Survey> charts;
    for (auto name:{"DE5NOCUX","DE5OSKIL","DE5OSROS","DE5NOHGL"}) charts.try_emplace(name);
    for (auto& layer:layers) {
        std::cerr<<"Checking "<<layer.name<<"\n";
        auto path=std::filesystem::path(argv[1])/(layer.name+".json");
        verify(path,layer.sha);
        std::ifstream stream(path);
        std::string row;
        // The hash-pinned archive has one GeoJSON feature per line.
        while (std::getline(stream,row)) {
            if (!row.starts_with("{\"type\": \"Feature\"")) continue;
            if (row.back()==',') row.pop_back();
            auto feature=Json::parse(row);
            auto attrs=feature.at("properties");
            if (!attrs["chart"].is_string()) continue;
            auto name=attrs.at("chart").get<std::string>();
            if (!charts.contains(name)) continue;
            auto& survey=charts.at(name);
            auto& geometry=feature.at("geometry");
            auto& coords=geometry.at("coordinates");
            Json source={{"source","Quelle: © BSH 2007, via quantenschaum/mapping"},
                {"chart",name},{"datum","unknown"},{"survey","unknown"},{"quality","unknown"},
                {"kind","charted"},{"units","m"},{"factor",10},{"license","GeoNutzV"},
                {"restrictions","Not for navigation. Archive compression test only."}};
            if (layer.name=="SOUNDG") {
                check(geometry.at("type")=="Point");
                auto z=attrs.at("VALSOU").get<double>()*10;
                check(std::abs(z-std::round(z))<1e-7);
                attrs.erase("VALSOU");
                Json individual;
                for(auto key:{"lnam","fidn","fids","rcid","id"}) {
                    if (attrs.contains(key)) {individual[key]=attrs.at(key);attrs.erase(key);}
                }
                auto& groups=survey.groups[attrs.dump()];
                if(groups.empty() || groups.back().points.size()==512) groups.emplace_back();
                auto& b=groups.back();
                if(b.points.empty()) {
                    b.source=source;
                    b.source["attributes"]=attrs;
                    b.source["archiveDate"]="2026-03-02";
                    b.source["sha256"]=layer.sha;
                }
                auto p=position(coords);
                if (std::abs(coords.at(0).get<double>()*1e7-p[0])>1e-4 ||
                    std::abs(coords.at(1).get<double>()*1e7-p[1])>1e-4)
                    individual["original"]=coords;
                b.source["identifiers"].push_back(individual);
                b.points.push_back({p[0],p[1],int(std::round(z))});
                ++survey.samples;
            } else {
                auto& b=survey.topology;
                b.source=source;
                b.source["archiveUpdate"]="2026-12-19";
                b.source["hashes"]={layers[0].sha,layers[1].sha};
                Shape s{attrs,{},layer.name=="DEPARE"};
                if(s.polygon) {
                    check(geometry.at("type")=="Polygon");
                    for(auto& ring:coords) s.paths.push_back(line(ring));
                    ++survey.areas;
                } else {
                    check(geometry.at("type")=="LineString");
                    s.paths.push_back(line(coords));
                    ++survey.contours;
                }
                for(auto& path:s.paths) survey.vertices+=path.size();
                b.shapes.push_back(std::move(s));
            }
        }
        check(stream.eof());
    }
    Json report;
    for(auto& [name,s]:charts) {
        std::cerr<<"Checking "<<name<<"\n";
        check(s.areas && s.samples && s.contours);
        size_t bytes=0;
        for(auto& [key,groups]:s.groups) for(auto& b:groups) bytes+=measure(b);
        report[name]={{"areas",s.areas},{"contours",s.contours},{"vertices",s.vertices},
            {"topologyBytes",measure(s.topology)},{"soundings",s.samples},{"pointBytes",bytes}};
    }
    std::cout<<report.dump(2)<<'\n';
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
