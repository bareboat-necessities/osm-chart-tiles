#pragma once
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
using Layers = std::map<std::string,std::map<std::string,Block>>;
// Bound the lifetime of decoded geometry to one physical tile. The
// catalog pointer is replaced only after every pack and row validates.
template<class Produce>
void attachTiles(const fs::path& index, Produce produce, const Layers* targets=nullptr) {
    osea::Catalog::open(index);
    auto catalog=Json::parse(std::ifstream(index));
    check(!catalog.contains("localEvaluation") && (!targets || !catalog.contains("hydrography")));
    auto generation=catalog.at("generation");
    catalog.erase("generation");
    check(generation==digest(catalog.dump()+"\n"));
    const auto dir=index.parent_path();
    size_t found=0;
    for (auto& tile:catalog.at("tiles")) {
        if (tile.contains("depth")) continue;
        const auto& blocks=produce(tile.at("id").get<std::string>());
        if (blocks.empty()) continue;
        Bytes pack;
        Json origins=Json::object();
        for (const auto& [id,block]:blocks) {
            const auto bytes=encode(block);
            check(decode(bytes)==block);
            varint(pack,bytes.size());
            pack.insert(pack.end(),bytes.begin(),bytes.end());
            origins[id]=block.source.at("datum");
            auto& metadata=catalog["hydrography"][id];
            check(metadata.is_null() || metadata==block.source);
            metadata=block.source;
            if (block.source.value("localOnly",false)) catalog["localEvaluation"]=true;
        }
        check(!origins.empty() && pack.size()<=(128u<<20));
        const auto hash=digest(pack);
        auto dest=dir/(hash+".depth.pack");
        save(dest.string()+".tmp",{reinterpret_cast<const char*>(pack.data()),pack.size()});
        fs::rename(dest.string()+".tmp",dest);
        auto& ref=tile["depth"];
        ref={{"bytes",pack.size()},{"sha256",hash}};
        if (origins.size()==1) {
            ref["source"]=origins.begin().key();
            ref["datum"]=origins.begin().value();
        } else {
            ref["sources"]=origins;
        }
        ++found;
    }
    if (targets && found!=targets->size()) {
        for (const auto& entry:*targets) {
            bool present=false;
            for (const auto& tile:catalog.at("tiles"))
                if (tile.at("id")==entry.first) { present=true; break; }
            if (!present) throw std::runtime_error("Missing hydrography target "+entry.first);
        }
        throw std::runtime_error("Unexpected hydrography target count");
    }
    check(found);
    catalog["generation"]=digest(catalog.dump()+"\n");
    const auto text=catalog.dump()+"\n";
    save(dir/(digest(text)+".catalog.json"),text);
    const auto incoming=dir/"hydro.candidate";
    save(incoming,text);
    osea::Catalog::open(incoming);
    fs::rename(incoming,index);
}
void attach(const fs::path& index, const Layers& cells) {
    const Layers::mapped_type empty;
    attachTiles(index,[&](const std::string& id) -> const auto& {
        auto it=cells.find(id);
        return it==cells.end()?empty:it->second;
    },&cells);
}
}
