// Copyright (c) 2026 Mikhail Grushinskiy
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
#include <set>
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
void verifyAndRemoveGeneration(Json& catalog) {
    auto generation=catalog.at("generation");
    catalog.erase("generation");
    check(generation==digest(catalog.dump()+"\n"));
}
using Layers = std::map<std::string,std::map<std::string,Block>>;
// Bound the lifetime of decoded geometry to one physical tile. The
// catalog pointer is replaced only after every pack and row validates.
template<class Produce>
void attachTiles(const fs::path& index, Produce produce, const Layers* targets=nullptr,
                 const Json& rebuild=Json::array()) {
    osea::Catalog::open(index);
    auto catalog=Json::parse(std::ifstream(index));
    check(!catalog.contains("localEvaluation") && (!targets || !catalog.contains("hydrography")));
    verifyAndRemoveGeneration(catalog);
    // Recompute complete ownership, never append an overlay to an already
    // occupied tile. Reject an incomplete set of co-owners or a survey.
    std::set<std::string> covered;
    if(!rebuild.empty()) {
        auto& headers=catalog.at("hydrography");
        for(const auto& id:rebuild) {
            auto key=id.get<std::string>();
            check(headers.at(key).at("kind")=="modeled");
            headers.erase(key);
        }
        for(auto& tile:catalog.at("tiles")) {
            if(!tile.contains("depth")) continue;
            const auto& d=tile.at("depth");
            size_t removed=0,total=1;
            if(d.contains("sources")) {
                total=d.at("sources").size();
                for(const auto& [key,value]:d.at("sources").items())
                    removed+=!headers.contains(key);
            } else removed=!headers.contains(d.at("source").get<std::string>());
            check(!removed || removed==total);
            if(removed) {
                tile.erase("depth");
                covered.insert(tile.at("id").get<std::string>());
            }
        }
    }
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
    // Better grids can cover all of a rebuilt source, which then has no tile
    // or header left. The cells it supplied must still have depth.
    for(const auto& tile:catalog.at("tiles")) {
        const auto id=tile.at("id").get<std::string>();
        if(covered.contains(id) && !tile.contains("depth"))
            throw std::runtime_error("Rebuilt models lost depth in "+id);
    }
    for(const auto& id:rebuild)
        if(!catalog.at("hydrography").contains(id.get<std::string>()))
            std::cerr<<"Superseded depth source "<<id.get<std::string>()<<'\n';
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

// A processing fingerprint is embedded in each compressed model frame.
// Prove the old product can be recovered exactly from the new geometry,
// without downloading the live packs or accepting different survey bytes.
inline Layers::mapped_type previousLayers(const Bytes& pack, const Json& previous) {
    Layers::mapped_type layers;
    Cursor cursor{pack};
    while (cursor.pos < pack.size()) {
        const auto size = cursor.number(pack.size());
        check(size <= pack.size() - cursor.pos);
        auto start = pack.begin() + cursor.pos;
        auto block = decode(Bytes(start, start + size));
        cursor.pos += size;
        auto id = block.source.at("dataset").get<std::string>();
        check(block.source.at("kind") == "modeled" && block.points.empty());
        if (!previous.contains(id)) continue;
        block.source.at("processingSha256") = previous.at(id).at("processingSha256");
        check(block.source == previous.at(id));
        check(layers.emplace(id, std::move(block)).second);
    }
    return layers;
}

// A tool change can refresh processing fingerprints even when an optional
// group is disabled. Never allow a dropped source or hide a mismatch when
// all headers are unchanged. The replay still has to match byte for byte.
inline bool canReplayModels(const Json& previous, const Json& current) {
    if (previous == current) return false;
    for (const auto& [id, header] : previous.items()) {
        if (!current.contains(id)) return false;
        auto updated = current.at(id);
        if (header.contains("processingSha256"))
            updated.at("processingSha256") = header.at("processingSha256");
        if (updated != header) return false;
    }
    return true;
}

// The caller supplies a disposable copy of the independently generated
// surveys-only catalog. Reuse the production attachment and encoding path.
inline void replayExistingModels(const fs::path& prior, const fs::path& next, const fs::path& copy) {
    const auto previous = osea::Catalog::open(prior).metadata.at("hydrography");
    const auto candidate = osea::Catalog::open(next);
    {
        auto catalog = Json::parse(std::ifstream(next));
        verifyAndRemoveGeneration(catalog);
    }
    candidate.verifyDepths();
    check(canReplayModels(previous, candidate.metadata.at("hydrography")));
    std::map<std::string, const osea::Tile*> tiles;
    for (const auto& tile : candidate.tiles) tiles.emplace(tile.id, &tile);
    attachTiles(copy, [&](const std::string& id) {
        const auto& tile = *tiles.at(id);
        if (tile.depthSha256.empty()) return Layers::mapped_type{};
        const auto path = next.parent_path() / (tile.depthSha256 + ".depth.pack");
        check(tile.depthBytes <= (4u << 20));
        Bytes pack(tile.depthBytes);
        std::ifstream input(path, std::ios::binary);
        check(bool(input.read(reinterpret_cast<char*>(pack.data()), pack.size())));
        check(digest(pack) == tile.depthSha256);
        return previousLayers(pack, previous);
    });
}
}
