#include "bands.hpp"
#include "pipeline.hpp"
#include <atomic>
#include <mutex>
#include <thread>

namespace chart {
namespace {
// Exactly the middle six columns and three rows of the original 15° grid.
// Every public step divides 15°, so the same edges work in all six bands.
constexpr Box scope{-30, 30, 60, 75};
using Group = vector<const osea::Tile *>;
using Grid = map<Box, Group>;
Box parent(Box box, double step) {
  for (int i : {0, 1}) {
    box[i] = step * std::floor(box[i] / step);
    box[i + 2] = box[i] + step;
  }
  return box;
}
struct Pack {
  J &manifest;
  J &tiles;
  File out;
  unsigned band;
  Box region;
  Bytes data;
  J rows = J::array();

  void flush() {
    if (data.empty()) return;
    auto digest = hash(data), name = digest + ".pack";
    save(out / name, data);
    manifest["assets"][name] = {{"band", band}, {"sha256", digest},
                                {"bytes", data.size()},
                                {"url", osea::packUrl(region, name)}};
    for (auto &row : rows) {
      row["pack"] = name;
      tiles.push_back(std::move(row));
    }
    data.clear();
    rows.clear();
  }
  void append(Box b, const Group &cells, const SheetReader &sheet,
              const Geography &geography) {
    const auto id = "b" + std::to_string(band) + "_" + tileId(b) + ".osea";
    vector<Block> blocks;
    Selection selection;
    if (band <= 3) {
      auto land = sheet(b, osea::bands.at(band - 1).surface);
      blocks.push_back(surfaceBlock(land.get(), b, id, 0, 6, false, nullptr));
    }
    if (band <= 2)
      regionalNames(cells, b, band, geography, blocks);
    else if (band == 4) {
      check(cells.size() == 1 && cells.front()->bounds == b, "detail grid");
      selection = selectDetail(*cells.front(), blocks);
    } else {
      for (auto t : cells)
        selectPassage(*t, band, blocks);
    }
    unsigned last = band < 4 ? band : selection.berthing ? 6 : 5;
    unsigned views = band < 4 ? osea::bandBit(band)
                              : osea::detailViews |
                                    (selection.berthing ? osea::bandBit(6) : 0);
    vector<size_t> counts(last - band + 1);
    Box display = b;
    size_t raw = 0, omitted = 0;
    for (auto &block : blocks) {
      expand(display, block.bounds);
      unsigned kept;
      auto frame = osea::source::publicFrame(
          block, selection.omitted, kept, band == 4 ? approachMask : nullptr);
      omitted += block.count - kept;
      block.count = kept;
      if (!kept)
        continue;
      // Each block belongs to every view whose visibility interval it
      // intersects. Without local berth evidence Harbor extends to scale 1.
      if (band < 4)
        block.localScale = block.scale;
      block.lod = osea::blockViews(views, block.scale);
      for (unsigned view = band; view <= last; ++view) {
        if (!(block.lod & osea::bandBit(view)))
          continue;
        if (block.kind)
          counts[view - band] += kept;
      }
      check(block.lod, "unreferenced public block");
      auto extra = compress(frame.inspection, 9);
      block.compressed = compress(frame.core, 12);
      block.coreBytes = block.compressed.size();
      block.coreRaw = frame.core.size();
      block.compressed.insert(block.compressed.end(), extra.begin(),
                              extra.end());
      block.size = frame.core.size() + frame.inspection.size();
      check(block.compressed.size() <= osea::Limits{}.blockBytes,
            "oversize compressed frame");
    }
    std::erase_if(blocks, [](auto &block) { return !block.count; });
    auto bytes = encodeSections(b, blocks, views, raw);
    check(bytes.size() <= 96u << 20 && raw <= osea::Limits{}.totalBytes &&
              blocks.size() <= osea::Limits{}.maxBlocks,
          "oversize " + id);
    if (data.size() + bytes.size() > (32u << 20))
      flush();
    rows.push_back({{"id", id},
                    {"display", display},
                    {"features", counts},
                    {"sha256", hash(bytes)},
                    {"offset", data.size()},
                    {"length", bytes.size()}});
    if (omitted)
      rows.back()["omittedContext"] = omitted;
    data.insert(data.end(), bytes.begin(), bytes.end());
  }
};
void verifyPacks(const File &file) {
  auto c = osea::Catalog::open(file);
  for (auto &[key, a] : c.metadata.at("assets").items())
    check(digest(file.parent_path() / key) == str(a, "sha256"), "bad pack " + key);
  std::atomic<size_t> next{0};
  std::mutex lock;
  std::exception_ptr error;
  auto worker = [&] {
    for (;;) {
      size_t i = next++;
      if (i >= c.tiles.size()) return;
      try {
        osea::verify(c.tiles[i]);
      } catch (...) {
        std::lock_guard guard(lock);
        error = std::current_exception();
        next = c.tiles.size();
        return;
      }
    }
  };
  {
    std::jthread a(worker), b(worker), d(worker);
    worker();
  }
  if (error) std::rethrow_exception(error);
}
} // namespace
void publishBands(const File &src, const File &cache, const File &out) {
  auto index = src / "catalog.json";
  validateCatalog(index);
  auto input = osea::source::Catalog::open(index);
  check(!input.tiles.empty(), "empty source grid");
  for (auto &[key, a] : input.metadata.at("assets").items())
    if (key.ends_with(".pack"))
      check(fs::file_size(src / key) == a.at("bytes") &&
                digest(src / key) == str(a, "sha256"), "bad source pack " + key);
  std::erase_if(input.tiles, [](const auto &t) {
    return !owns(scope, {t.bounds[0], t.bounds[1]});
  });
  check(!input.tiles.empty(), "no working cells inside the public grid");
  fs::create_directories(out);
  J cat = {{"format", 4},
           {"schema", 4},
           {"publicBounds", scope},
           {"bands", osea::bandTable()},
           {"sourceCatalogSHA256", digest(index)},
           {"sourceCellCount", input.tiles.size()},
           {"assets", J::object()},
           {"tiles", J::array()}};
  for (auto k : {"profile", "basemap", "attribution", "scamin", "mapping",
                 "targetFC", "fcVerified", "progress", "sourceInventory",
                 "sourceOrder", "sources", "bindingIndex"})
    if (input.metadata.contains(k)) cat[k] = input.metadata.at(k);
  // A grouped chart may draw records from multiple regional generations.
  // Resolve the original quarter-degree cell before interpreting its indices.
  {
    auto source = readJson(index);
    for (auto &tile : source.at("tiles"))
      if (auto b = tile.at("bounds").get<Box>(); owns(scope, {b[0], b[1]}))
        cat["sourceRegions"][str(tile, "id")] = tile.at("region");
  }
  cat["coverage"] = "Broad surfaces use OSMSHP. Detailed community coverage is partial. Depth unknown.";
  const auto sheet = sheetReader(cache);
  const auto geography = loadGeography(cache, cat);
  cat["detailSurface"] = {{"source", "OSMSHP Full"},
                          {"regionalCorrections", true},
                          {"approachToleranceDegrees", .000045}};
  cat["broadSurface"] = {{"source", "OSMSHP Full"}, {"toleranceDegrees", broadTolerance}};
  cat["frontagePolicy"] = 2;
  // The three detail bands share the same grid. Decide frontage once for
  // each working cell, then release its index before opening the next one.
  std::array<J, 4> tables;
  static_assert(osea::bands[3].step == osea::bands[4].step &&
                osea::bands[4].step == osea::bands[5].step);
  for (unsigned band = 1; band <= 4; ++band) {
    const auto &spec = osea::bands[band - 1];
    map<Box, Grid> areas;
    auto group = [&](Box b) -> Group & {
      return areas[parent(b, 15)][parent(b, spec.step)];
    };
    // Only the two broad bands fill gaps between working cells.
    if (band <= 2)
      for (double x = scope[0]; x < scope[2]; x += spec.step)
        for (double y = scope[1]; y < scope[3]; y += spec.step)
          group({x, y, x + spec.step, y + spec.step});
    for (auto &tile : input.tiles)
      group(tile.bounds).push_back(&tile);
    for (auto &[region, grid] : areas) {
      Pack pack{cat, tables[band - 1], out, band, region};
      for (auto &[box, cells] : grid)
        pack.append(box, cells, sheet, geography);
      pack.flush();
    }
  }
  for (size_t i = 0; i < tables.size(); ++i) {
    std::cout << osea::bands[i].name << " " << tables[i].size() << " charts" << std::endl;
    for (auto &row : tables[i]) cat["tiles"].push_back(std::move(row));
  }
  cat["generation"] = hash(serial(cat));
  auto data = serial(cat);
  check(data.size() <= osea::Limits{}.catalogBytes, "oversize scale catalog");
  auto immutable = out / (hash(data) + ".catalog.json");
  save(immutable, data);
  verifyPacks(immutable);
  save(out / "catalog.json", data);
}
} // namespace chart
