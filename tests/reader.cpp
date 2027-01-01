// Copyright (c) 2026 Mikhail Grushinskiy
#include <fstream>
#include <future>
#include <iostream>
#include "source.hpp"
#include <zstd.h>
using namespace osea;
namespace worker = osea::source;
void check(bool b) {
  if (!b)
    throw std::runtime_error("test assertion failed");
}
template <class Fn> void rejects(Fn fn) {
  try {
    fn();
  } catch (const std::exception &) {
    return;
  }
  check(false);
}
// A deep-water hint belongs only to the working preview. The public core
// must carry the same full-pattern surface for either value of that hint.
void waterPattern() {
  auto encode = [](bool reduced) {
    const auto empty = Json::array();
    auto row = Json::array({"water", 0, {{"osea:reducePattern", reduced}},
                            empty, empty, empty, nullptr, false,
                            {{2, 0, 0, 100, 0, 0, 100, -100, -100}}, empty, ""});
    auto raw = Json::to_cbor(Json::array({{"UnsurveyedArea"}, {row}}));
    worker::Block block{0, 0, 1, 0, {0, 0, .25, .25}, raw.size(), {}};
    auto &data = block.compressed;
    data.resize(ZSTD_compressBound(raw.size()));
    auto n = ZSTD_compress(data.data(), data.size(), raw.data(), raw.size(), 1);
    check(!ZSTD_isError(n));
    data.resize(n);
    unsigned kept = 0;
    auto result = worker::publicFrame(block, {}, kept);
    check(kept == 1 && !result.core.empty());
    return result.core;
  };
  check(encode(true) == encode(false));
}
// Repeat a synthetic shoreline at all five levels. Only the selected
// level is decoded.
void denseSurface(const Tile &source) {
  Tile tile{source.file.string() + ".dense"};
  auto empty = Json::array();
  Json doc = Json::array({{"LandArea"}, Json::array()});
  auto &row = doc[1].emplace_back(
      Json::array({"land",
                   0,
                   Json::object(),
                   empty,
                   empty,
                   empty,
                   nullptr,
                   false,
                   {{2, 0, 0, 100, 0, 100, 100, -200, -100}},
                   empty,
                   ""}));
  auto write = [&](unsigned thematic = 0) {
    auto raw = Json::to_cbor(doc);
    std::vector<char> block(ZSTD_compressBound(raw.size()));
    auto n =
        ZSTD_compress(block.data(), block.size(), raw.data(), raw.size(), 1);
    check(!ZSTD_isError(n));
    std::ofstream out(tile.file, std::ios::binary);
    auto put = [&](uint32_t value) {
      for (int i = 0; i < 4; i++)
        out.put(char(value >> (8 * i)));
    };
    auto bounds = [&] {
      for (auto value : {0, 0, 2500000, 2500000})
        put(value);
    };
    out.write("OSEA\1\0\1\0", 8);
    bounds();
    const unsigned blocks = 5 + thematic;
    put(blocks);
    for (unsigned i = 0; i < blocks; i++) {
      put((1u << 16) | (i < 5 ? i << 8 : 1u));
      put(i < 5 ? 0 : 7999);
      bounds();
      put(28 + blocks * 36 + i * n);
      put(n);
      put(raw.size());
    }
    for (unsigned i = 0; i < blocks; i++)
      out.write(block.data(), n);
    check(out.good());
  };
  auto &line = row[9].emplace_back(Json::array({1, 0, 0}));
  // More than three million integers and 8 MiB decoded, with signed
  // deltas kept inside the tile. The Zstd window stays below 8 MiB.
  for (int i = 0; i < 1600000; ++i) {
    line.push_back(i % 2 ? -500 : 500);
    line.push_back(i % 2 ? -800 : 800);
  }
  write();
  auto stats = worker::read(tile, {}, [](Feature &&f) {
    const auto &points = f.realEdges.at(0).points;
    check(points.size() == 1600001);
    check(points[1599999].lonE7 == 500 && points[1599999].latE7 == 800);
    check(points.back().lonE7 == 0 && points.back().latE7 == 0);
  });
  check(stats.features == 1 && stats.decoded > (8u << 20));
  Limits tight;
  tight.surfaceBytes = stats.decoded - 1;
  rejects([&] { worker::read(tile, {}, [](Feature &&) {}, tight); });
  row[2]["metadata"] = std::move(row[9]);
  row[9] = empty;
  write();
  rejects([&] { worker::read(tile, {}, [](Feature &&) {}); });
  // Amsterdam exceeds 128 MiB across many independent frames. Repeat
  // one path under the 8 MiB thematic cap to keep the fixture small.
  constexpr size_t points = 800001;
  row[9] = std::move(row[2]["metadata"]);
  auto &path = row[9][0];
  path.erase(path.begin() + 1 + 2 * points, path.end());
  row[2] = {{"scaleMinimum", 7999}};
  write(32);
  auto full = worker::read(tile, {}, [](Feature &&f) {
    check(f.realEdges.at(0).points.size() == points);
  });
  check(full.blocks == 33 && full.decoded > (128u << 20));
  worker::Query overview;
  overview.scale = 10000000;
  tight = {};
  tight.totalBytes = full.decoded / 33;
  auto coarse = worker::read(tile, overview, [](Feature &&) {}, tight);
  check(coarse.blocks == 1 && coarse.decoded * 33 == full.decoded);
  rejects([&] { worker::read(tile, {}, [](Feature &&) {}, tight); });
  row[2] = Json::object();
  for (auto bad : {Json(1.5), Json(uint64_t(1) << 32), Json(-2147483649LL),
                   Json(1800000001), Json::array()}) {
    row[9] = Json::array({Json::array({1, 0, 0, bad, 0})});
    write();
    rejects([&] { worker::read(tile, {}, [](Feature &&) {}); });
  }
  std::filesystem::remove(tile.file);
}
int main(int argc, char **argv) try {
  check(argc == 2);
  Tile t{argv[1]};
  auto visit = [](Feature &&) {};
  auto one = [&]() { return worker::read(t, worker::Query{}, visit).features; };
  auto other = std::async(std::launch::async, one);
  check(one() == other.get());
  worker::verify(t);
  waterPattern();
  denseSurface(t);
  std::stop_source cancel;
  cancel.request_stop();
  rejects([&]() { worker::read(t, worker::Query{}, visit, {}, cancel.get_token()); });
  Limits limits;
  limits.blockBytes = 10;
  rejects([&]() { worker::read(t, worker::Query{}, visit, limits); });
  limits = {};
  auto all = worker::read(t, {}, visit);
  limits.totalBytes = all.decoded;
  check(worker::read(t, {}, visit, limits).blocks == all.blocks);
  --limits.totalBytes;
  rejects([&]() { worker::read(t, worker::Query{}, visit, limits); });
  limits = {};
  limits.maxBlocks = 1;
  rejects([&]() { worker::read(t, worker::Query{}, visit, limits); });
  limits = {};
  limits.windowLog = 1;
  rejects([&]() { worker::read(t, worker::Query{}, visit, limits); });
  worker::Query q;
  q.features = false;
  check(worker::read(t, q, visit).blocks == 1);
  q.level = 5;
  rejects([&]() { worker::read(t, q, visit); });
  return 0;
} catch (std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
