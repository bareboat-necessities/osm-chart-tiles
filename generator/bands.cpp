// Copyright (c) 2026 Mikhail Grushinskiy
#include "bands.hpp"
#include "index.hpp"
#include <osea/index.hpp>
#include "pipeline.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace chart {
namespace {
// Keep Coastal parents with at least one published detail cell. All
// working cells still contribute corrections and names to bands 1 and 2.
set<Cell> detailExclusions() {
  set<Cell> result;
  for (const auto &cells : cfg("detail-exclusions"))
    for (const auto &cell : cells)
      check(result.insert(cell.get<Cell>()).second, "duplicate detail exclusion");
  return result;
}
bool excluded(const set<Cell> &cells, const Box &b) {
  return cells.contains({int(b[0] * 4), int(b[1] * 4)});
}
using Group = vector<const osea::Tile *>;
using Grid = map<Box, Group>;
Box parent(Box box, double step) {
  for (int i : {0, 1}) {
    box[i] = step * std::floor(box[i] / step);
    box[i + 2] = box[i] + step;
  }
  return box;
}
// Never split a 15-degree area across writers. Pack boundaries and row
// order are therefore identical for any partition count.
struct Partition {
  set<Box> regions;
  set<string> packs;
  Partition(const vector<osea::Tile> &input, BandPart part) {
    const Box scope = chartBounds();
    const Box baselineScope = market() == "europe" ? Box{-30, 30, 60, 75} : scope;
    map<Box, uint64_t> cost;
    // Keep all existing broad-water regions. Beyond the original grid only
    // admit 15° areas with actual working cells (islands and coastal extensions).
    for (double x = baselineScope[0]; x < baselineScope[2]; x += 15)
      for (double y = baselineScope[1]; y < baselineScope[3]; y += 15)
        cost[{x, y, x + 15, y + 15}] = 1;
    for (auto &t : input)
      if (owns(scope, {t.bounds[0], t.bounds[1]}))
        cost.try_emplace(parent(t.bounds, 15), 1);
    check(part.count && part.count <= cost.size() && part.number < part.count,
          "invalid band partition");
    for (auto &t : input)
      if (auto it = cost.find(parent(t.bounds, 15)); it != cost.end())
        it->second += t.length;
    vector<pair<uint64_t, Box>> largest;
    for (auto &[region, bytes] : cost) largest.emplace_back(bytes, region);
    std::sort(largest.rbegin(), largest.rend());
    vector<uint64_t> loads(part.count);
    for (auto &[bytes, region] : largest) {
      auto it = std::min_element(loads.begin(), loads.end());
      if (it == loads.begin() + part.number) regions.insert(region);
      *it += bytes;
    }
    for (auto &t : input)
      if (regions.contains(parent(t.bounds, 15)))
        packs.insert(t.file.filename().string());
  }
};

struct Slice {
  J row;
  Bytes bytes;
  SquareIndex index;
};

struct Pack {
  J &manifest;
  J &tiles;
  File out;
  unsigned band;
  Box region{};
  Bytes data{};
  J rows = J::array();
  map<Box, SquareIndex> indexes{};

  void flush() {
    if (data.empty()) return;
    auto digest = hash(data), name = digest + ".pack";
    save(out / name, data);
    manifest["assets"][name] = {{"band", band}, {"sha256", digest},
                                {"bytes", data.size()},
                                {"url", str(manifest.at("releases"), "charts") + osea::packSquare(region) + "/" + name}};
    for (auto &row : rows) {
      row["pack"] = name;
      tiles.push_back(std::move(row));
    }
    data.clear();
    rows.clear();
  }
  void append(Slice slice) {
    indexes[region].merge(std::move(slice.index));
    if (data.size() + slice.bytes.size() > (32u << 20))
      flush();
    slice.row["offset"] = data.size();
    rows.push_back(std::move(slice.row));
    data.insert(data.end(), slice.bytes.begin(), slice.bytes.end());
  }
};

Slice encodeTile(Box b, unsigned band, const Group &cells, const SheetReader &sheet,
                 const Geography &geography, PassageIndex &passage,
                 const Muted &muted) try {
  const auto id = "b" + std::to_string(band) + "_" + tileId(b) + ".osea";
  vector<Block> blocks;
  Selection selection;
  auto mute = [&](size_t first, const Box &cell) {
    if (auto *ids = muted.at(cell))
      for (; first < blocks.size(); ++first) blocks[first].muted = ids;
  };
  if (band <= 3) {
    auto land = surface(sheet(b, osea::bands.at(band - 1).surface));
    vector<Geo> water;
    vector<GridBank> banks;
    for (auto cell : cells) {
      auto &entry = passage.at(cell->bounds);
      if (band == 3) {
        const auto first = blocks.size();
        entry = selectPassage(*cell, band, blocks);
        mute(first, cell->bounds);
      }
      auto mask = std::move(entry.water[band - 1]);
      if (!mask.empty()) {
        water.push_back(fromWkb(mask));
        banks.insert(banks.end(), entry.banks.begin(), entry.banks.end());
      }
    }
    Geo original;
    if (!water.empty() && !empty(land.get())) {
      original = std::move(land);
      auto mask = surface(dissolve(std::move(water)));
      land = surface(minus(original.get(), mask.get()));
    }
    blocks.insert(blocks.begin(),
                  surfaceBlock(land.get(), b, id, 0, 6, false, nullptr,
                               original.get(), banks, osea::bands[band - 1].grid));
  }
  if (band <= 2)
    regionalNames(cells, b, band, geography, passage, muted, blocks);
  else if (band == 4) {
    check(cells.size() == 1 && cells.front()->bounds == b, "detail grid");
    selection = selectDetail(*cells.front(), blocks);
    mute(0, b);
  }
  const unsigned last = band < 4 ? band : osea::bands.size();
  const unsigned views = band < 4 ? osea::bandBit(band) : osea::detailViews;
  vector<size_t> counts(last - band + 1);
  Box display = b;
  size_t raw = 0, omitted = 0;
  osea::source::Shoreline shore;
  SquareIndex index;
  const auto place = [&](vector<osea::Feature> &rows, const Block &block) {
    index.collect(rows, band, block.scale);
    block.layers = osea::source::layerMask(rows);
    return placeBlock(rows, block, b, band == 4);
  };
  for (auto &block : blocks) {
    expand(display, block.bounds);
    block.grid = osea::bands[band - 1].grid;
    block.origin = {e7(b[0]), e7(b[1])};
    unsigned kept;
    auto frame = osea::source::publicFrame(block, selection.omitted, kept, place, &shore);
    omitted += block.count - kept;
    block.count = kept;
    if (!kept)
      continue;
    // Each block belongs to every view whose visibility interval it
    // intersects. Harbor extends to scale 1.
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
    auto extra = osea::source::compressFrame(frame.inspection, 19);
    block.compressed = osea::source::compressFrame(frame.core, 19, frame.cuts);
    block.coreBytes = block.compressed.size();
    block.coreRaw = frame.core.size();
    block.infoRaw = frame.inspection.size();
    raw += block.coreRaw + block.infoRaw;
    block.compressed.insert(block.compressed.end(), extra.begin(),
                            extra.end());
    check(block.compressed.size() <= osea::Limits{}.blockBytes,
          "oversize compressed frame");
  }
  std::erase_if(blocks, [](auto &block) { return !block.count; });
  auto bytes = encodeChart(b, blocks, views, shore.used);
  check(bytes.size() <= 96u << 20 && raw <= osea::Limits{}.totalBytes &&
            blocks.size() <= osea::Limits{}.maxBlocks,
        "oversize " + id);
  J row = {{"id", id}, {"display", display}, {"features", counts}, {"sourceCells", cells.size()},
           {"sha256", hash(bytes)}, {"length", bytes.size()}};
  if (omitted)
    row["omittedContext"] = omitted;
  return {std::move(row), std::move(bytes), std::move(index)};
} catch (const std::exception &e) {
  throw std::runtime_error("b" + std::to_string(band) + "_" + tileId(b) +
                           ".osea: " + e.what());
}

// The charts of one band in this part.
struct Stage {
  struct Task {
    Box region, bounds;
    const Group *cells;
  };
  Pack pack;
  map<Box, Grid> areas{};
  vector<Task> tasks{};
  vector<std::optional<Slice>> ready{};
  size_t next = 0, written = 0;
  double work = 0; // seconds of all workers together
};

// Workers share the charts of all bands. Broad charts come first, but each
// one reads what the Coastal charts below it have found and waits for them.
// Only the writer chooses pack boundaries. Allow workers to pass slow
// city tiles, but stop assigning work at 128 MiB of ready data or eight tasks
// of a band per worker. Each active encoder may still produce one bounded slice.
void generate(vector<Stage> &stages, const SheetReader &sheet,
              const Geography &geography, PassageIndex &passage, const Muted &muted,
              unsigned jobs, const set<Cell> &cuts) {
  map<Box, size_t> waiting; // unfinished Coastal charts below a broad chart
  auto above = [](const Box &b) {
    return std::array{parent(b, osea::bands[0].step), parent(b, osea::bands[1].step)};
  };
  size_t left = 0;
  for (auto &stage : stages) {
    for (const auto &[region, grid] : stage.areas)
      for (const auto &[box, cells] : grid) {
        stage.tasks.push_back({region, box, &cells});
        if (stage.pack.band == 3)
          for (auto &broad : above(box)) ++waiting[broad];
      }
    stage.ready.resize(8 * jobs);
    left += stage.tasks.size();
  }
  const auto started = Clock::now();
  size_t buffered = 0;
  std::mutex mutex;
  std::condition_variable_any changed;
  std::exception_ptr error;
  auto pick = [&]() -> Stage * {
    if (buffered >= (128u << 20)) return nullptr;
    for (auto &stage : stages) {
      if (stage.next == stage.tasks.size() || stage.next - stage.written >= stage.ready.size())
        continue;
      if (stage.pack.band <= 2)
        if (auto it = waiting.find(stage.tasks[stage.next].bounds); it != waiting.end() && it->second)
          continue;
      return &stage;
    }
    return nullptr;
  };
  auto worker = [&](std::stop_token stop) {
    try {
      for (;;) {
        std::unique_lock lock(mutex);
        Stage *stage = nullptr;
        changed.wait(lock, stop, [&] {
          return error || (stage = pick()) || std::ranges::all_of(stages, [](auto &s) {
                   return s.next == s.tasks.size();
                 });
        });
        if (stop.stop_requested() || error || !stage) return;
        const auto i = stage->next++;
        const auto &task = stage->tasks[i];
        lock.unlock();
        const auto begin = Clock::now();
        auto slice = encodeTile(task.bounds, stage->pack.band, *task.cells,
                                sheet, geography, passage, muted);
        lock.lock();
        stage->work += seconds(begin);
        if (stage->pack.band == 3)
          for (auto &broad : above(task.bounds)) --waiting.at(broad);
        buffered += slice.bytes.size();
        stage->ready[i % stage->ready.size()].emplace(std::move(slice));
        changed.notify_all();
      }
    } catch (...) {
      std::lock_guard lock(mutex);
      if (!error) error = std::current_exception();
      changed.notify_all();
    }
  };
  vector<std::jthread> workers;
  for (size_t i = 0; i < std::min<size_t>(jobs, left); ++i)
    workers.emplace_back(worker);
  for (; left; --left) {
    std::unique_lock lock(mutex);
    auto finished = [](const Stage &s) { return s.ready[s.written % s.ready.size()].has_value(); };
    auto stage = stages.end();
    changed.wait(lock, [&] {
      return error || (stage = std::ranges::find_if(stages, finished)) != stages.end();
    });
    if (error) std::rethrow_exception(error);
    auto &slot = stage->ready[stage->written % stage->ready.size()];
    auto result = std::move(*slot);
    const auto &task = stage->tasks[stage->written];
    buffered -= result.bytes.size();
    slot.reset();
    const bool last = ++stage->written == stage->tasks.size();
    lock.unlock();
    changed.notify_all();
    auto &pack = stage->pack;
    if (pack.region != task.region) {
      pack.flush();
      pack.region = task.region;
    }
    // The Coastal pass also populates the passage index used by the
    // two broad bands. Suppress only the finished slice, so even at
    // the new boundary every retained slice is byte-for-byte stable.
    if (pack.band != 3 ||
        std::any_of(task.cells->begin(), task.cells->end(), [&](auto *cell) {
          return !excluded(cuts, cell->bounds);
        }))
      pack.append(std::move(result));
    if (last) {
      pack.flush();
      lock.lock();
      std::cout << osea::bands[pack.band - 1].name << " charts ready after "
                << seconds(started) << " s, " << stage->work << " s of work" << std::endl;
    }
  }
}
void verifyPacks(const File &file) {
  auto c = osea::Catalog::open(file);
  for (auto &[key, a] : c.metadata.at("assets").items())
    check(digest(file.parent_path() / key) == str(a, "sha256"), "bad pack " + key);
  for (const auto &a : c.assets("names")) osea::NameIndex().add(a.file);
  for (const auto &a : c.assets("waterways")) osea::WaterwayGraph().add(a.file);
  std::atomic<size_t> next{0};
  std::mutex lock;
  std::exception_ptr error;
  auto worker = [&] {
    for (;;) {
      size_t i = next++;
      if (i >= c.tiles.size()) return;
      try {
        const auto &tile = c.tiles[i];
        if (tile.band <= 4) {
          // verify() checks both streams and the original geometry of every
          // block, including blocks hidden at Approach. The later views
          // share this exact range and digest by construction in Catalog.
          osea::verify(tile);
        } else {
          // Check the mask, directory and expected count for every sibling
          // without inflating the same validated streams two more times.
          osea::Query directory;
          directory.surfaces = directory.features = false;
          osea::read(tile, directory, {});
        }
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
void bandInputs(const File &index, BandPart part) {
  validateCatalog(index);
  auto input = osea::source::Catalog::open(index);
  const Partition assigned(input.tiles, part);
  for (auto &name : assigned.packs) {
    auto &a = input.metadata.at("assets").at(name);
    std::cout << str(a, "url") << '\t' << name << '\t' << str(a, "sha256") << '\n';
  }
  check(bool(std::cout.flush()), "cannot write band inputs");
}

void publishBands(const File &src, const File &cache, const File &out,
                  unsigned jobs, BandPart part) {
  check(jobs >= 1 && jobs <= 8, "band worker count must be between 1 and 8");
  const auto started = Clock::now();
  auto index = src / "catalog.json";
  validateCatalog(index);
  auto input = osea::source::Catalog::open(index);
  check(!input.tiles.empty(), "empty source grid");
  const Partition assigned(input.tiles, part);
  for (auto &key : assigned.packs) {
    auto &a = input.metadata.at("assets").at(key);
    check(fs::file_size(src / key) == a.at("bytes") &&
              digest(src / key) == str(a, "sha256"), "bad source pack " + key);
  }
  const auto scope = chartBounds();
  std::erase_if(input.tiles, [&](const auto &t) {
    return !owns(scope, {t.bounds[0], t.bounds[1]});
  });
  check(!input.tiles.empty(), "no working cells inside the public grid");
  fs::create_directories(out);
  J cat = {{"format", 7},
           {"schema", 7},
           {"releases", {{"charts", releaseUrl("tiles-" + market() + "-v7-")},
                         {"catalog", releaseUrl("tiles-" + market() + "-catalog-v7/")}}},
           {"publicBounds", scope},
           {"bands", osea::bandTable()},
           {"sourceCatalogSHA256", digest(index)},
           {"sourceRegions", J::object()},
           {"coverageEvidence", J::object()},
           {"assets", J::object()},
           {"tiles", J::array()}};
  for (auto k : {"profile", "basemap", "attribution", "scamin", "mapping",
                 "targetFC", "fcVerified", "progress", "sourceInventory",
                 "sourceOrder", "sources", "bindingIndex", "inlandAdditionsSha256", "maxLatitude"})
    if (input.metadata.contains(k)) cat[k] = input.metadata.at(k);
  cat["basemap"] = basemapInputs(cat.at("basemap"));
  const auto cuts = detailExclusions();
  // One limit can be labelled in cells of different regions. The first cell
  // keeps the label, preferably one with its own chart. The whole catalog
  // decides, so every partition agrees.
  Muted muted;
  {
    auto source = readJson(index);
    map<string, set<pair<bool, Box>>> labels;
    for (auto &tile : source.at("tiles"))
      if (auto b = tile.at("bounds").get<Box>();
          tile.contains("limitLabels") && owns(scope, {b[0], b[1]}))
        for (auto &id : tile.at("limitLabels"))
          labels[id].emplace(excluded(cuts, b), b);
    for (auto &[id, cells] : labels)
      for (auto it = std::next(cells.begin()); it != cells.end(); ++it)
        muted.cells[it->second].insert(id);
    // A grouped chart may draw records from multiple regional generations.
    // Resolve the original quarter-degree cell before interpreting its indices.
    for (auto &tile : source.at("tiles"))
      if (auto b = tile.at("bounds").get<Box>(); owns(scope, {b[0], b[1]})) {
        if (excluded(cuts, b)) continue;
        const auto id = str(tile, "id");
        cat["sourceRegions"][id] = tile.at("region");
        auto evidence = tile.value("coverageEvidence", J::object());
        evidence["sourceFeatures"] = tile.at("features");
        evidence["inputs"] = tile.value("inputs", J::array());
        evidence["thematic"] = tile.at("features") == 0 ? "surface-only" : "community";
        cat["coverageEvidence"][id] = std::move(evidence);
      }
  }
  cat["coverage"] = "Broad surfaces use OSMSHP. Detailed community coverage is partial. Depth unknown.";
  cat["sourceCellCount"] = cat["sourceRegions"].size();
  cat["coveragePolicy"] = 3;
  cat["detailExclusionsSha256"] = digest(config / "detail-exclusions.json");
  const auto sheet = sheetReader(cache);
  const auto geography = loadGeography(cache, cat);
  cat["detailSurface"] = {{"source", "OSMSHP Full"},
                          {"regionalCorrections", true},
                          {"approachToleranceDegrees", .000045}};
  cat["broadSurface"] = {{"source", "OSMSHP"},
                         {"levels", broadLevels},
                         {"toleranceDegrees", broadTolerance},
                         {"waterToleranceDegrees", waterTolerance},
                         {"regionalWaterCorrections", true}};
  cat["frontagePolicy"] = 2;
  cat["passagePolicy"] = 2;
  // The two detail bands share the same grid. Decide frontage once for
  // each working cell, then release its index before opening the next one.
  std::array<J, 4> tables;
  static_assert(osea::bands[3].step == osea::bands[4].step);
  // Index promotions during the Coastal scan. Broad bands can then skip
  // local frames without discarding low-ranked route fragments.
  PassageIndex passage;
  vector<Stage> stages;
  for (unsigned band : {1u, 2u, 3u, 4u}) {
    const auto &spec = osea::bands[band - 1];
    auto &areas = stages.emplace_back(Pack{cat, tables[band - 1], out, band}).areas;
    auto group = [&](Box b, const osea::Tile *tile) {
      auto region = parent(b, 15);
      if (!assigned.regions.contains(region)) return;
      if (band == 3) passage.try_emplace(b);
      auto &cells = areas[region][parent(b, spec.step)];
      if (tile) cells.push_back(tile);
    };
    // Only the two broad bands fill gaps between working cells.
    if (band <= 2)
      for (auto region : assigned.regions)
        for (double x = region[0]; x < region[2]; x += spec.step)
          for (double y = region[1]; y < region[3]; y += spec.step)
            group({x, y, x + spec.step, y + spec.step}, nullptr);
    for (auto &tile : input.tiles)
      if (band != 4 || !excluded(cuts, tile.bounds)) group(tile.bounds, &tile);
  }
  generate(stages, sheet, geography, passage, muted, jobs, cuts);
  // Harbor charts come last because they know the exact position of a name.
  map<Box, SquareIndex> indexes;
  for (unsigned band : {3u, 1u, 2u, 4u})
    for (auto &[region, index] : stages[band - 1].pack.indexes)
      indexes[region].merge(std::move(index));
  for (auto &[region, index] : indexes) index.write(cat, out, region);
  for (size_t i = 0; i < tables.size(); ++i) {
    std::cout << osea::bands[i].name << " " << tables[i].size() << " charts" << std::endl;
    for (auto &row : tables[i]) cat["tiles"].push_back(std::move(row));
  }
  cat["generation"] = hash(serial(cat));
  auto data = serial(cat);
  check(data.size() <= osea::Limits{}.catalogBytes, "oversize scale catalog");
  auto immutable = out / (hash(data) + ".catalog.json");
  save(immutable, data);
  const auto verifyStart = Clock::now();
  verifyPacks(immutable);
  std::cout << "Verified in " << seconds(verifyStart) << " s, total " << seconds(started) << " s" << std::endl;
  save(out / "catalog.json", data);
}

// Each worker verifies its own immutable packs. Recheck their manifests
// against the frozen working catalog before exposing the combined result.
void joinBands(const File &input, const File &out, const vector<File> &files) {
  validateCatalog(input);
  auto source = osea::source::Catalog::open(input);
  const auto sourceHash = digest(input);
  check(files.size() >= 2 && files.size() <= 32, "invalid partition count");
  J manifest;
  J assets = J::object();
  map<std::tuple<unsigned, Box, Box>, J> tiles;
  for (unsigned i = 0; i < files.size(); ++i) {
    const Partition assigned(source.tiles, {i, unsigned(files.size())});
    osea::Catalog::open(files[i]);
    auto part = readJson(files[i]);
    auto generation = str(part, "generation");
    part.erase("generation");
    check(generation == hash(serial(part)) && str(part, "sourceCatalogSHA256") == sourceHash,
          "band partition from another source or modified in transit");
    for (auto &[key, a] : part.at("assets").items()) {
      check(!assets.contains(key), "duplicate band pack");
      assets[key] = std::move(a);
    }
    for (auto &row : part.at("tiles")) {
      auto tile = osea::tileIdentity(row.at("id"));
      auto region = parent(tile.bounds, 15);
      check(assigned.regions.contains(region) &&
                tiles.emplace(std::tuple{tile.band, region, tile.bounds}, std::move(row)).second,
            "duplicate or misplaced chart");
    }
    part.erase("assets");
    part.erase("tiles");
    if (i == 0) manifest = std::move(part);
    else check(part == manifest, "inconsistent partition metadata");
  }
  const auto scope = chartBounds();
  const auto cuts = detailExclusions();
  set<std::tuple<unsigned, Box, Box>> expected;
  for (unsigned band : {1u, 2u, 3u, 4u}) {
    double step = osea::bands.at(band - 1).step;
    if (band < 3) {
      const Partition all(source.tiles, {0, 1});
      for (auto region : all.regions)
        for (double x = region[0]; x < region[2]; x += step)
          for (double y = region[1]; y < region[3]; y += step) {
            Box b{x, y, x + step, y + step};
            expected.emplace(band, region, b);
          }
    } else {
      for (auto &t : source.tiles)
        if (owns(scope, {t.bounds[0], t.bounds[1]}) &&
            !excluded(cuts, t.bounds))
          expected.emplace(band, parent(t.bounds, 15), parent(t.bounds, step));
    }
  }
  check(tiles.size() == expected.size(), "incomplete partition set");
  manifest["assets"] = std::move(assets);
  for (const auto &key : expected)
    manifest["tiles"].push_back(std::move(tiles.at(key)));
  manifest["generation"] = hash(serial(manifest));
  const auto bytes = serial(manifest);
  fs::create_directories(out);
  auto index = out / (hash(bytes) + ".catalog.json");
  save(index, bytes);
  osea::Catalog::open(index);
  save(out / "catalog.json", bytes);
}
} // namespace chart
