// Copyright (c) 2026 Mikhail Grushinskiy
#include "../examples/describe.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <osea/index.hpp>
#include <set>
// The files in tests/vectors belong to published format 7. Every later reader,
// in any language, has to decode them into the same rows.
using namespace osea;
int main(int argc, char **argv) try {
  // A new vector gets its expected rows with --write. Never use it to accept
  // a changed answer for an existing one.
  const bool write = argc == 3 && argv[2] == std::string_view("--write");
  if (argc != 2 && !write) throw std::runtime_error("vector-tests DIRECTORY [--write]");
  const std::filesystem::path dir = argv[1];
  std::set<std::string> seen;
  auto compare = [&](const std::string &name, const std::vector<Json> &rows) {
    const auto path = dir / (name + ".jsonl");
    if (write && !std::filesystem::exists(path)) {
      std::ofstream out(path);
      for (auto &row : rows) out << row.dump() << '\n';
    }
    std::ifstream in(path);
    std::vector<Json> expected;
    for (std::string line; std::getline(in, line);) expected.push_back(Json::parse(line));
    if (expected != rows) throw std::runtime_error("different rows in " + name);
    seen.insert(name + ".jsonl");
  };
  for (auto &entry : std::filesystem::directory_iterator(dir)) {
    const auto file = entry.path();
    const auto stem = file.stem().string();
    if (file.extension() == ".osea") {
      auto tile = tileIdentity(file.filename().string());
      tile.file = file;
      const unsigned last = tile.band == 4 ? 5 : tile.band;
      for (; tile.band <= last; ++tile.band) {
        std::vector<Json> rows;
        const auto stats = read(tile, {}, [&](Feature &&f) { rows.push_back(describe(f)); });
        if (stats.unknown) throw std::runtime_error("unknown name in " + stem);
        verify(tile);
        compare(stem + ".band" + std::to_string(tile.band), rows);
      }
    } else if (file.extension() == ".names") {
      NameIndex index;
      index.add(file);
      std::vector<Json> rows;
      for (auto &p : index.places())
        rows.push_back({{"names", p.names}, {"type", p.type}, {"object", p.object}, {"scale", p.scale},
                        {"position", {p.position.lonE7, p.position.latE7}}});
      compare(stem + ".names", rows);
    } else if (file.extension() == ".waterways") {
      WaterwayGraph graph;
      graph.add(file);
      compare(stem + ".waterways", {{{"nodes", graph.nodes()}, {"edges", graph.edges()}}});
    }
  }
  for (auto &entry : std::filesystem::directory_iterator(dir))
    if (const auto name = entry.path().filename().string(); name.ends_with(".jsonl") && !seen.contains(name))
      throw std::runtime_error("no vector for " + name);
  if (seen.size() < 9) throw std::runtime_error("missing vectors");
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
