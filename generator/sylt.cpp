// Copyright (c) 2026 Mikhail Grushinskiy
// Historical research survey referenced to NN. Export only for opt-in evaluation.
#include <osea/hydro.hpp>
#include <fstream>
#include <filesystem>
#include <memory>
#include <iostream>
#include <sstream>
#include <openssl/evp.h>
using namespace osea::hydro;
namespace {
constexpr auto digest="0644b5c4e92f44657342fa502b59e0b4a936f98cb888ae180fb7d36c063281b1";
void verify(std::ifstream& input) {
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    check(ctx && EVP_DigestInit_ex(ctx.get(),EVP_sha256(),nullptr)==1);
    char buf[65536];
    while(input.read(buf,sizeof buf) || input.gcount())
        check(EVP_DigestUpdate(ctx.get(),buf,input.gcount())==1);
    unsigned char out[32];
    check(input.eof() && EVP_DigestFinal_ex(ctx.get(),out,nullptr)==1);
    std::string text;
    for (auto b:out) {
        text+="0123456789abcdef"[b>>4];
        text+="0123456789abcdef"[b&15];
    }
    check(text==digest);
    input.clear();
    input.seekg(0);
}
struct Sample {
    Point p;
    std::array<int,5> extra; // lon E9 and lat E8 residuals, UTM cm, milliseconds of day
};
int scaled(double value,double factor) {
    double n=value*factor;
    check(std::isfinite(n) && std::abs(n)<=INT32_MAX && std::abs(n-std::round(n))<1e-4);
    return int(std::round(n));
}
std::uint64_t morton(const Sample& s) {
    std::uint64_t key=0;
    for(unsigned i=0;i<32;++i)
        for(unsigned j=0;j<2;++j)
            key|=std::uint64_t((std::uint32_t(s.p[j])>>i)&1)<<(2*i+j);
    return key;
}
std::size_t measure(const std::vector<Sample>& rows,Json header,bool exact,std::string prefix={}) {
    std::size_t total=0;
    for(size_t start=0;start<rows.size();start+=4096) {
        auto end=std::min(rows.size(),start+4096);
        Block b;
        b.source=header;
        for(auto i=start;i<end;++i) b.points.push_back(rows[i].p);
        if(exact) {
            Bytes values;
            for(unsigned j=0;j<5;++j) {
                std::int64_t prev=0;
                for(auto i=start;i<end;++i) {
                    auto v=rows[i].extra[j];
                    delta(values,v-prev);
                    prev=v;
                }
            }
            b.source["lonE9_latE8_residuals_UTM32cm_timeMs"]=Json::binary(std::move(values));
        }
        auto payload=encode(b);
        auto roundtrip=decode(payload);
        check(roundtrip==b);
        if(exact) {
            Cursor c{roundtrip.source.at("lonE9_latE8_residuals_UTM32cm_timeMs").get_binary()};
            for(unsigned j=0;j<5;++j) {
                int prev=0;
                for(auto i=start;i<end;++i) {
                    prev=c.next(prev,INT32_MAX);
                    check(prev==rows[i].extra[j]);
                }
            }
            check(c.pos==c.bytes.size());
        }
        if(!prefix.empty()) {
            std::ofstream output(prefix+"-"+std::to_string(start)+".oh7",std::ios::binary);
            output.write(reinterpret_cast<const char*>(payload.data()),payload.size());
            output.close();
            check(bool(output));
        }
        total+=payload.size();
    }
    return total;
}
}
int main(int argc,char** argv) try {
#ifdef OSEA_GERMAN_SOUNDINGS
    if(argc==3) std::filesystem::create_directories(argv[2]);
    else
#endif
    if(argc!=2) throw std::runtime_error("usage: osea-sylt PANGAEA.898407.tsv [output directory requires OSEA_GERMAN_SOUNDINGS=ON]");
    std::ifstream input(argv[1],std::ios::binary);
    verify(input);
    std::string line,citation;
    while(std::getline(input,line)) {
        if(line.starts_with("Citation:")) citation=line.substr(10);
        if(line.starts_with("Latitude\t")) break;
    }
    check(!citation.empty());
    std::map<std::string,std::vector<Sample>> days;
    while(std::getline(input,line)) {
        double lat,lon,e,n,z;
        std::string stamp;
        std::istringstream row(line);
        check(bool(row>>lat>>lon>>e>>n>>stamp>>z) && stamp.size()==23);
        auto ms=((std::stoi(stamp.substr(11,2))*60+std::stoi(stamp.substr(14,2)))*60+
                  std::stoi(stamp.substr(17,2)))*1000+std::stoi(stamp.substr(20));
        auto x=int(std::round(lon*1e7)),y=int(std::round(lat*1e7));
        days[stamp.substr(0,10)].push_back({{x,y,scaled(z,100)},
            {scaled(lon-x/1e7,1e9),scaled(lat-y/1e7,1e8),scaled(e,100),scaled(n,100),ms}});
    }
    std::size_t count=0,track=0,sorted=0,detail=0,sortedDetail=0;
    for(auto& [day,rows]:days) {
        Json header={{"source",citation},{"survey",day},{"datum","Normal Null, EGG97, geoid separation 40.17 m"},
            {"kind","measured"},{"factor",100},{"units","m"},{"quality","postprocessed, quality checked single beam"},
            {"restrictions","historical research survey, not for navigation"},{"sha256",digest},
            {"license","https://creativecommons.org/licenses/by/4.0/"},
            {"changes","Grouped by date, coordinates and depth delta coded"},{"attributes",Json::object()}};
#ifdef OSEA_GERMAN_SOUNDINGS
        if(argc==3) {
            // Residuals and time deltas belong to the exact point sequence.
            // Split into physical cells before serializing those streams.
            auto source=header;
            source["dataset"]="PANGAEA.898407";
            source["country"]="DE";
            source["attributes"]={{"SCAMIN","5000"},{"SORDAT",day}};
            std::map<Vertex,std::vector<Sample>> cells;
            for(auto& sample:rows)
                cells[{sample.p[0]/2500000,sample.p[1]/2500000}].push_back(sample);
            for(auto& [cell,samples]:cells) {
                const auto name="sylt-"+day+"-"+std::to_string(cell[0])+"-"+std::to_string(cell[1]);
                measure(samples,source,true,(std::filesystem::path(argv[2])/name).string());
            }
        }
#endif
        count+=rows.size();
        track+=measure(rows,header,false);
        detail+=measure(rows,header,true);
        std::stable_sort(rows.begin(),rows.end(),[](auto& a,auto& b){return morton(a)<morton(b);});
        sorted+=measure(rows,header,false);
        sortedDetail+=measure(rows,header,true);
    }
    check(count==537586);
    std::cout<<Json{{"soundings",count},{"trackE7Bytes",track},{"mortonE7Bytes",sorted},
                    {"trackExactBytes",detail},{"mortonExactBytes",sortedDetail}}<<'\n';
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
