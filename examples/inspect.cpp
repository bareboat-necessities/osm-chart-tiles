#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <osea/reader.hpp>
#include <set>
#include <sstream>
#include <string_view>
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
using namespace osea;
#ifdef OSEA_SOURCE_INSPECT
#include "source.hpp"
namespace dataset = osea::source;
#else
namespace dataset = osea;
#endif
template <class T> T numeric(std::string_view arg) {
  T value{};
  auto end = arg.data() + arg.size();
  auto r = std::from_chars(arg.data(), end, value);
  if (r.ec != std::errc{} || r.ptr != end || !std::isfinite(value))
    throw std::runtime_error("invalid number");
  return value;
}

// Copy only the selected byte ranges. Verify the actual copies before exposing
// them.
static void extract(const std::vector<Tile> &tiles,
                    const std::filesystem::path &dir) {
  if (!std::filesystem::create_directory(dir))
    throw std::runtime_error("extraction requires a new directory");
  std::array<char, 65536> buffer{};
  for (auto t : tiles) {
    std::ifstream in(t.file, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    in.seekg(t.offset);
    auto target = dir / t.id;
    t.file = dir / (t.id + ".part");
    t.offset = 0;
    {
      std::ofstream out(t.file, std::ios::binary);
      out.exceptions(std::ios::badbit | std::ios::failbit);
      for (auto left = t.length; left;) {
        auto n = std::min<uint64_t>(left, buffer.size());
        in.read(buffer.data(), n);
        out.write(buffer.data(), n);
        left -= n;
      }
      out.close();
    }
    dataset::verify(t);
    std::filesystem::rename(t.file, target);
  }
}

int main(int argc, char **argv) try {
  if (argc < 2)
    throw std::runtime_error(
        "osea-inspect TILE|CATALOG [--catalog-only] [--verify] [--dump] "
        "[--scale N] [--id ID] "
        "[--bounds W S E N] [--repeat N] [--extract NEW_DIRECTORY] "
        "[--features-only|--surfaces-only] [--render-only]");
  dataset::Query q;
  std::optional<std::filesystem::path> output;
  bool validate = false, dump = false, catalogOnly = false;
  unsigned repeat = 1;
  for (int i = 2; i < argc; i++) {
    std::string a = argv[i];
    auto next = [&]() {
      if (++i == argc)
        throw std::runtime_error("missing argument");
      return argv[i];
    };
    if (a == "--catalog-only")
      catalogOnly = true;
    else if (a == "--verify")
      validate = true;
    else if (a == "--dump")
      dump = true;
    else if (a == "--id")
      q.id = next();
    else if (a == "--scale")
      q.scale = numeric<unsigned>(next());
    else if (a == "--extract")
      output = next();
#ifdef OSEA_SOURCE_INSPECT
    else if (a == "--level")
      q.level = numeric<unsigned>(next());
#endif
    else if (a == "--render-only")
      q.inspection = false;
    else if (a == "--features-only")
      q.surfaces = false;
    else if (a == "--surfaces-only")
      q.features = false;
    else if (a == "--repeat")
      repeat = numeric<unsigned>(next());
    else if (a == "--bounds") {
      for (double &v : q.bounds)
        v = numeric<double>(next());
    } else
      throw std::runtime_error("unknown option");
  }
  if (!repeat || (!q.features && !q.surfaces))
    throw std::runtime_error("invalid repeat, level or section selection");
  std::filesystem::path file = argv[1];
  std::vector<Tile> tiles;
#ifdef OSEA_SOURCE_INSPECT
  if (file.extension() == ".osea")
    tiles.push_back(Tile{file});
  else
    tiles = dataset::Catalog::open(file).query(q.bounds);
#else
  if (file.extension() == ".osea") {
    auto tile = tileIdentity(file.filename().string());
    tile.file = file;
    tiles.push_back(tile);
  } else {
    auto catalog = Catalog::open(file);
    tiles = catalogOnly || (validate && !q.scale && !output)
                ? std::move(catalog.tiles) : catalog.query(q.bounds, q.scale);
  }
#endif
  if (catalogOnly) {
    if (file.extension() == ".osea" || output || dump || validate)
      throw std::runtime_error("catalog-only requires a catalog alone");
    std::cout << tiles.size() << " indexed tiles\n";
    return 0;
  }
  if (output) {
    if (file.extension() == ".osea")
      throw std::runtime_error("extraction requires a catalog");
    extract(tiles, *output);
  }
  for (unsigned r = 0; r < repeat; r++) {
    auto start = std::chrono::steady_clock::now();
    uint64_t bytes = 0, count = 0, compressed = 0;
    std::set<std::string> symbols;
    for (auto &t : tiles) {
      if (validate)
        dataset::verify(t);
      auto result = dataset::read(t, q, [&](Feature &&f) {
        if (f.ownsSymbol && !symbols.insert(std::to_string(t.band) + "/" + f.id).second)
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
