#include <chrono>
#include <fstream>
#include <sstream>
// Linux reports this process's high-water mark since exec, excluding the
// launcher.
static long peakKiB() {
  std::ifstream status("/proc/self/status");
  std::string line;
  while (std::getline(status, line)) {
    if (line.starts_with("VmHWM:")) {
      std::istringstream value(line.substr(6));
      long n{};
      if (value >> n)
        return n;
    }
  }
  return 0;
}
#include <iostream>
#include <osea/reader.hpp>
#include <set>
using namespace osea;
int main(int argc, char **argv) try {
  if (argc < 2)
    throw std::runtime_error(
        "osea-inspect TILE|CATALOG [--verify] [--dump] [--scale N] [--id ID] "
        "[--bounds W S E N] [--repeat N]");
  Query q;
  bool validate = false, dump = false;
  unsigned repeat = 1;
  for (int i = 2; i < argc; i++) {
    std::string a = argv[i];
    auto next = [&]() {
      if (++i == argc)
        throw std::runtime_error("missing argument");
      return argv[i];
    };
    if (a == "--verify")
      validate = true;
    else if (a == "--dump")
      dump = true;
    else if (a == "--id")
      q.id = next();
    else if (a == "--scale")
      q.scale = std::stoul(next());
    else if (a == "--repeat")
      repeat = std::stoul(next());
    else if (a == "--bounds") {
      for (double &v : q.bounds)
        v = std::stod(next());
    } else
      throw std::runtime_error("unknown option");
  }
  std::filesystem::path file = argv[1];
  std::vector<Tile> tiles;
  if (file.extension() == ".osea")
    tiles.push_back(Tile{file});
  else
    tiles = Catalog::open(file).query(q.bounds);
  for (unsigned r = 0; r < repeat; r++) {
    auto start = std::chrono::steady_clock::now();
    uint64_t bytes = 0, count = 0, compressed = 0;
    std::set<std::string> symbols;
    for (auto &t : tiles) {
      if (validate)
        verify(t);
      auto result = read(t, q, [&](Feature &&f) {
        if (f.ownsSymbol && !symbols.insert(f.id).second)
          throw std::runtime_error("duplicate symbol " + f.id);
        if (dump) {
          Json j = {{"id", f.id},
                    {"type", f.type},
                    {"attributes", f.attributes},
                    {"source", f.source},
                    {"origin", f.provenance},
                    {"reason", f.visibilityReason},
                    {"owner", f.ownsSymbol}};
          if (f.anchor)
            j["anchor"] = {f.anchor->lonE7, f.anchor->latE7};
          for (auto &a : f.associations)
            j["links"].push_back({a.type, a.target});
          for (auto key : {"paths", "edges"}) {
            auto &paths =
                key == std::string("paths") ? f.geometry : f.realEdges;
            for (auto &path : paths) {
              Json p = Json::array({int(path.kind)});
              for (auto v : path.points) {
                p.push_back(v.lonE7);
                p.push_back(v.latE7);
              }
              j[key].push_back(std::move(p));
            }
          }
          std::cout << j.dump() << '\n';
        }
      });
      count += result.features;
      bytes += result.decoded;
      compressed += result.compressed;
    }
    std::cerr << Json{{"rows", count},
                      {"peakKiB", peakKiB()},
                      {"symbols", symbols.size()},
                      {"tiles", tiles.size()},
                      {"decoded", bytes},
                      {"compressed", compressed},
                      {"ms", std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() - start)
                                 .count()}}
                     .dump()
              << '\n';
  }
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
