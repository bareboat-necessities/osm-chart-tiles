// Copyright (c) 2026 Mikhail Grushinskiy
#include "pipeline.hpp"
namespace chart {
namespace {
const string baseURL = "https://github.com/bareboat-necessities/"
                       "osm-chart-tiles/releases/download/";
string buildTag() { return "tiles-" + market() + "-build-v7"; }

// Only the producer uses these inputs. Group by longitude to keep each
// inventory small and separate from the public 15° scale-band releases.
string area(Box b) {
  const int west = 15 * int(std::floor(b[0] / 15));
  return buildTag() + (west < 0 ? "-w" : "-e") + std::to_string(std::abs(west));
}
string url(const string &tag, const string &name) {
  return baseURL + tag + "/" + name;
}
constexpr size_t maxPack = 96u << 20;

void put(const File &out, J &catalog, const string &key, const string &data,
         const string &tag = buildTag()) {
  auto h = hash(data);
  check(key.starts_with(h + ".") && File(key).filename() == key &&
            data.size() <= 128u << 20,
        "bad immutable asset " + key);
  save(out / key, data);
  catalog["assets"][key] = {
      {"url", url(tag, key)}, {"bytes", data.size()}, {"sha256", h}};
}
void finish(const File &out, J &catalog) {
  catalog.erase("generation");
  catalog["generation"] = hash(serial(catalog));
  auto raw = serial(catalog);
  check(raw.size() <= 32u << 20, "catalog too large");
  auto file = out / (hash(raw) + ".catalog.json");
  save(file, raw);
  validateCatalog(file);
  save(out / "catalog.json", raw);
}
J templateCatalog() {
  auto region = cfg("europe");
  auto rev = std::getenv("GITHUB_SHA");
  return {
      {"format", 1},
      {"schema", 1},
      {"generatorRevision", rev ? J(rev) : J(nullptr)},
      {"extensions", 1},
      {"scamin", policy.at("policy").at("scamin")},
      {"mapping", policy.at("policy").at("mapping")},
      {"grid", region.at("step")},
      {"basemap", cfg("basemap")},
      {"attribution",
       "© OpenStreetMap contributors, ODbL 1.0 "
       "https://www.openstreetmap.org/copyright • OpenSeaMap • OpenCPN OSMSHP"},
      {"availability", J::object()},
      {"tiles", J::array()},
      {"assets", J::object()},
      {"sources", J::object()},
      {"compression", {{"codec", "zstd"}, {"maxWindow", 8 << 20}}},
      {"profile", "Community regional preview. Not for navigation. Final S-101 "
                  "2.1.0 FC verification pending."},
      {"outside", "unavailable"},
      {"thematicCoverage",
       "sources[region].view is the OSM sample window. Surface-only elsewhere "
       "within each tile. Crossing objects may extend beyond samples."},
      {"targetFC", "2.1.0"},
      {"fcVerified", false},
      {"bindingIndex", digest(config / "bindings.json")},
      {"regions", region.at("regions")}};
}
// Bound the ordinary download size while still admitting a single large
// tile up to the format limit. Group pointers, leaving catalog order intact.
void packTiles(const File &out, J &cat, const vector<J *> &changed, auto read) {
  map<string, vector<J *>> groups;
  for (auto t : changed)
    groups[area(t->at("bounds"))].push_back(t);
  for (auto &[tag, group] : groups) {
    string buf;
    vector<J *> pending;
    auto flush = [&] {
      if (buf.empty())
        return;
      auto name = hash(buf) + ".pack";
      put(out, cat, name, buf, tag);
      for (auto t : pending) {
        (*t)["pack"] = name;
        (*t)["url"] = url(tag, name);
      }
      buf.clear();
      pending.clear();
    };
    for (auto t : group) {
      size_t length = t->at("length");
      check(length > 0 && length <= maxPack, "invalid tile length");
      if (buf.size() + length > (32u << 20))
        flush();
      auto data = read(*t, length);
      check(data.size() == length && hash(data) == str(*t, "sha256"),
            "bad tile bytes " + str(*t, "id"));
      (*t)["offset"] = buf.size();
      pending.push_back(t);
      buf += data;
    }
    flush();
  }
}
struct Product {
  File src, out;
  J cat = templateCatalog(), reports = J::object();
  J old = {
      {"tiles", J::array()}, {"sources", J::object()}, {"assets", J::object()}};
  set<string> ids;
  string identity;
  Product(File input, File dest) : src(input), out(dest) {
    fs::create_directories(out);
  }
  void append(J &t, Box box, const string &key) {
    string id = tileId(box) + ".osea";
    check(t.at("id") == id && t.at("bounds") == J(box) &&
              t.at("state") == "available" && ids.insert(id).second,
          "duplicate or unplanned tile " + id);
    auto &state = cat["availability"][key];
    if (t.at("features") != 0)
      state = "available";
    else if (state.is_null())
      state = "empty-nautical";
    t["region"] = key;
    cat["tiles"].push_back(std::move(t));
  }
  void window(const string &key) {
    auto r = readJson(src / (key + ".region.json"));
    auto spec = cfg("europe").at("regions").at(key);
    check(r.at("region") == key && r.at("step") == cat.at("grid") &&
              r.at("sources").at("view") == spec.at("view"),
          "window identity");
    cat["regions"][key] = spec;
    if (r.at("bathymetry") == true)
      cat["bathymetry"] = cfg("etopo");
    auto &meta = cat["sources"][key] = r.at("sources");
    if (!identity.empty())
      meta["planSha256"] = identity;
    for (auto &v : meta.at("inputs"))
      if (v.contains("snapshot")) {
        string name = v.at("snapshot");
        check(name.size() == 72 && name.ends_with(".osm.pbf") &&
                  File(name).filename() == name,
              "bad snapshot name");
        put(out, cat, name, bytes(src / name));
      }
    auto &report = reports[key] = readJson(src / (key + ".report.json"));
    report.erase("seconds");
    report.erase("peakKiB");
    size_t i = 0;
    cells(spec.at("view").get<Box>(), [&](Cell c) {
      auto &t = r.at("tiles").at(i++);
      Box b = bounds(c[0], c[1]);
      auto id = tileId(b) + ".osea";
      check(t.at("id") == id && t.at("region") == key, "window tile identity");
      append(t, b, key);
    });
    check(i == r.at("tiles").size(), "extra window tiles");
  }
  void worker(const J &plan, const string &job) {
    auto &work = plan.at("jobs").at(job);
    string key = "coast-" + job;
    auto w = readJson(src / ("worker-" + job + ".json"));
    check(w.at("plan") == identity && w.at("job") == job &&
              J(keys(w.at("sources"))) == work.at("inputs"),
          "wrong worker " + job);
    for (auto &[name, meta] : w.at("sources").items()) {
      auto &slot = cat["sourceInventory"][name];
      check((slot.is_null() || slot == meta) &&
                meta.at("url") == plan.at("sources").at(name) &&
                !str(meta, "date").empty() && str(meta, "sha256").size() == 64,
            "inconsistent source " + name);
      slot = meta;
    }
    cat["sources"][key] = {{"inputKeys", work.at("inputs")},
                           {"planSha256", identity}};
    reports[key] = std::move(w.at("report"));
    size_t n = work.at("cells").size();
    auto &edges = w.at("edges");
    check(n && w.at("tiles").size() == n && edges.size() == 20 * n,
          "incomplete worker");
    for (size_t i = 0; i < n; ++i) {
      auto &t = w.at("tiles").at(i);
      auto &entry = work.at("cells").at(i);
      Cell c = entry.at(0);
      Box b = bounds(c[0], c[1]);
      check(entry.at(1) == t.at("inputs"), "unplanned input");
      auto start = edges.begin() + 20 * i;
      t["seams"] = seams(b, J(start, start + 20));
      cat["regions"][key]["tiles"].push_back(t.at("id"));
      append(t, b, key);
    }
  }
  void retain(const File &prior) {
    validateCatalog(prior / "catalog.json");
    old = readJson(prior / "catalog.json");
    old["basemap"] = basemapInputs(old.at("basemap"));
    for (auto k : {"schema", "extensions", "format", "basemap", "grid"})
      check(old.at(k) == cat.at(k), "incompatible baseline");
    auto &order = old.at("sourceOrder");
    check(order.size() <= cat.at("sourceOrder").size() &&
              std::equal(order.begin(), order.end(),
                         cat.at("sourceOrder").begin()),
          "source ordinal change");
    J before;
    for (auto &[name, a] : old.at("assets").items())
      if (name.ends_with(".preservation.json")) {
        check(before.is_null() && digest(prior / name) == str(a, "sha256"),
              "bad retained report");
        before = readJson(prior / name);
      }
    check(keys(before) == keys(old.at("sources")), "missing retained evidence");
    set<string> kept;
    map<string, set<string>> retainedTiles;
    for (auto &t : old.at("tiles"))
      if (!ids.contains(str(t, "id")) &&
          (!cat.contains("maxLatitude") || t.at("bounds").at(1) < cat.at("maxLatitude"))) {
        string region = t.at("region");
        kept.insert(region);
        retainedTiles[region].insert(str(t, "id"));
        check(!cat.at("sources").contains(region),
              "partial replacement " + region);
        cat["tiles"].push_back(t);
      }
    auto &inventory = cat["sourceInventory"];
    for (auto &[name, prev] : old.at("sourceInventory").items()) {
      if (!inventory.contains(name))
        continue;
      auto &m = inventory.at(name);
      check(m.at("date") >= prev.at("date") &&
                (m.at("url") != prev.at("url") ||
                 (m.at("sha256") == prev.at("sha256") &&
                  m.at("bytes") == prev.at("bytes") &&
                  m.at("date") == prev.at("date"))),
            "source regression " + name);
    }
    for (auto &key : kept) {
      for (auto k : {"sources", "regions", "availability"})
        cat[k][key] = old.at(k).at(key);
      if (cat.contains("maxLatitude") && cat["regions"][key].contains("tiles")) {
        auto &listed = cat["regions"][key]["tiles"];
        const auto &actual = retainedTiles.at(key);
        std::erase_if(listed.get_ref<J::array_t &>(), [&](const J &id) {
          return !actual.contains(id.get<string>());
        });
      }
      reports[key] = std::move(before.at(key));
      auto &s = cat["sources"][key];
      if (key == "offshore")
        cat["bathymetry"] = old.at("bathymetry");
      if (s.contains("inputs"))
        for (auto &item : s.at("inputs"))
          if (item.contains("snapshot")) {
            auto name = str(item, "snapshot");
            cat["assets"][name] = old.at("assets").at(name);
          }
      if (s.contains("inputKeys"))
        for (string name : s.at("inputKeys")) {
          auto &prev = old.at("sourceInventory").at(name);
          if (!inventory.contains(name))
            inventory[name] = prev;
          auto &rev = s["revisions"];
          if (!rev.contains(name) && inventory[name] != prev)
            rev[name] = prev;
          if (rev.contains(name) && rev.at(name) == inventory[name])
            rev.erase(name);
          if (rev.empty())
            s.erase("revisions");
        }
    }
  }
  void coastal(const J &plan, const Names &jobs, const string &prior,
               bool rolling) {
    identity = hash(serial(plan));
    auto controls = cfg("europe");
    check(plan.at("translationSha256") == digest(config / "translation.json") &&
              plan.at("bindingIndex") == cat.at("bindingIndex") &&
              plan.at("roadMetres") == controls.at("roadMetres") &&
              plan.at("shoreMetres") == controls.at("shoreMetres"),
          "unverified mapping policy");
    cat["profile"] = (market() == "europe" ? "European"s : market()) +
                     " coasts and inland waterways community preview. "
                     "Not for navigation. Final S-101 FC verification pending.";
    cat["thematicCoverage"] =
        "Full cells with OSM input limited to listed Geofabrik extracts. "
        "Consult tile.inputs, sourceOrder and sourceInventory. Empty areas do "
        "not imply safe water.";
    cat["regions"] = J::object();
    cat["sourceInventory"] = J::object();
    cat["coastalPolicy"] = plan.at("policy");
    cat["extractIndexSha256"] = plan.at("indexSha256");
    cat["pilot"] = plan.at("pilot");
    for (auto k : {"sourceOrder", "inlandIndexSha256", "inlandPolicySha256"})
      cat[k] = plan.at(k);
    if (plan.contains("maxLatitude")) cat["maxLatitude"] = plan.at("maxLatitude");
    if (plan.contains("inlandAdditionsSha256"))
      cat["inlandAdditionsSha256"] = plan.at("inlandAdditionsSha256");
    check(!rolling || plan.at("pilot").is_null(), "cannot publish pilot");
    set<string> pending;
    if (controls.at("regions").contains("offshore"))
      pending.insert("offshore");
    for (auto &j : keys(plan.at("jobs")))
      pending.insert("coast-" + j);
    for (auto &job : jobs) {
      if (job == "offshore")
        window(job);
      else
        worker(plan, job);
    }
    check(!ids.empty(), "no incoming cells");
    if (prior != "-")
      retain(prior);
    set<string> dates;
    for (auto &[key, s] : cat.at("sources").items())
      if (str(s, "planSha256") == identity) {
        pending.erase(key);
        check(!s.contains("revisions") || s.at("revisions").empty(),
              "inconsistent revision");
        if (s.contains("inputKeys"))
          for (string name : s.at("inputKeys")) {
            auto &meta = cat.at("sourceInventory").at(name);
            check(meta.at("url") == plan.at("sources").at(name),
                  "wrong source revision");
            if (plan.contains("supplemental") &&
                name == str(plan.at("supplemental"), "name")) {
              check(meta.at("sha256") == plan.at("supplemental").at("sha256") &&
                        meta.at("date") == plan.at("supplemental").at("date"),
                    "unverified supplementary snapshot");
            } else {
              dates.insert(meta.at("date").get<string>());
            }
          }
      }
    check(dates.size() <= 1, "mixed replication timestamps");
    if (rolling)
      cat["progress"] = {{"planSha256", identity},
                         {"complete", pending.empty()},
                         {"pending", pending},
                         {"expected", plan.at("jobs").size() + controls.at("regions").count("offshore")}};
    else
      check(keys(cat.at("sourceInventory")) == keys(plan.at("sources")),
            "incomplete inventory");
  }
  size_t pack() {
    check(!ids.empty() && keys(reports) == keys(cat.at("sources")),
          "incomplete reports");
    validateReports(reports);
    auto &tiles = cat.at("tiles");
    std::sort(tiles.begin(), tiles.end(), [](const J &a, const J &b) {
      return std::tie(a.at("region"), a.at("id")) <
             std::tie(b.at("region"), b.at("id"));
    });
    map<string, const J *> previous;
    for (auto &t : old.at("tiles"))
      previous.emplace(t.at("id").get<string>(), &t);
    map<string, map<size_t, size_t>> shared;
    vector<J *> changed;
    for (auto &t : tiles) {
      string id = t.at("id");
      size_t length = t.at("length");
      auto it = previous.find(id);
      if (it != previous.end() && it->second->at("sha256") == t.at("sha256") &&
          it->second->at("length") == length) {
        if (ids.contains(id))
          check(fs::file_size(src / id) == length &&
                    digest(src / id) == str(t, "sha256"),
                "bad repeated tile " + id);
        auto &p = *it->second;
        for (auto k : {"offset", "url", "pack"})
          t[k] = p.at(k);
        shared[str(t, "pack")].emplace(t.at("offset").get<size_t>(), length);
        continue;
      }
      changed.push_back(&t);
    }
    packTiles(out, cat, changed, [&](const J &t, size_t length) {
      auto id = str(t, "id");
      auto path = src / id;
      osea::source::verify({path, 0, length, t.at("sha256"), id, t.at("bounds"),
                    t.at("display")});
      return bytes(path, maxPack);
    });
    for (auto &[name, ranges] : shared) {
      auto &asset = cat["assets"][name] = old.at("assets").at(name);
      asset.erase("unused");
      size_t end = 0;
      auto gap = [&](size_t pos) {
        check(pos >= end, "overlapping slices");
        if (pos > end)
          asset["unused"].push_back({end, pos - end});
      };
      for (auto &[offset, length] : ranges) {
        gap(offset);
        end = offset + length;
      }
      gap(asset.at("bytes"));
    }
    auto report = serial(reports);
    put(out, cat, hash(report) + ".preservation.json", report);
    finish(out, cat);
    std::cout << J{{"changedTiles", changed.size()},
                   {"reusedTiles", tiles.size() - changed.size()},
                   {"tiles", tiles.size()},
                   {"assets", cat.at("assets").size()}}
              << "\n";
    return changed.size();
  }
};
// List the waiting jobs that can be published together. A held job keeps its
// prior tiles, so dropping one can also expose a mismatch at its neighbours.
// The batch command still verifies the complete result independently.
Names compatible(const J &plan, const File &src, const string &prior,
                 const Names &jobs) {
  struct Tile {
    string job;
    J seams;
  };
  map<Cell, Tile> retained, incoming;
  auto cell = [](const J &t) {
    Box b = t.at("bounds");
    return Cell{int(std::floor(b[0] * 4)), int(std::floor(b[1] * 4))};
  };
  if (prior != "-") {
    const auto catalog = readJson(File(prior) / "catalog.json");
    for (auto &t : catalog.at("tiles"))
      if (!plan.contains("maxLatitude") ||
          t.at("bounds").at(1) < plan.at("maxLatitude"))
        retained[cell(t)] = {"", t.at("seams")};
  }
  auto add = [&](Cell c, const string &job, const J &edges) {
    check(incoming.emplace(c, Tile{job, edges}).second,
          "duplicate incoming cell " + job);
  };
  for (auto &job : jobs) {
    if (job == "offshore") {
      const auto r = readJson(src / "offshore.region.json");
      for (auto &t : r.at("tiles"))
        add(cell(t), job, t.at("seams"));
      continue;
    }
    const auto w = readJson(src / ("worker-" + job + ".json"));
    const auto &work = plan.at("jobs").at(job).at("cells");
    const auto &edges = w.at("edges");
    check(edges.size() == 20 * work.size(), "incomplete worker " + job);
    for (size_t i = 0; i < work.size(); ++i) {
      Cell c = work.at(i).at(0);
      auto start = edges.begin() + 20 * i;
      add(c, job, seams(bounds(c[0], c[1]), J(start, start + 20)));
    }
  }
  set<string> active(jobs.begin(), jobs.end());
  auto owner = [&](Cell c) -> const Tile * {
    if (auto it = incoming.find(c); it != incoming.end() && active.contains(it->second.job))
      return &it->second;
    auto it = retained.find(c);
    return it == retained.end() ? nullptr : &it->second;
  };
  set<Cell> all;
  for (auto *side : {&retained, &incoming})
    for (auto &[c, t] : *side)
      all.insert(c);
  while (true) {
    set<string> drop;
    std::optional<pair<string, string>> both;
    for (auto c : all) {
      auto *t = owner(c);
      if (!t)
        continue;
      for (int axis : {0, 1}) {
        Cell next = c;
        next[axis]++;
        auto *u = owner(next);
        if (!u || t->seams.at(axis ? "N" : "E") == u->seams.at(axis ? "S" : "W"))
          continue;
        check(!t->job.empty() || !u->job.empty(), "mismatched prior catalog");
        // Settle mismatches with prior tiles first. They can resolve a
        // mismatch between two incoming jobs.
        if (t->job.empty())
          drop.insert(u->job);
        else if (u->job.empty())
          drop.insert(t->job);
        else if (!both)
          both = {t->job, u->job};
      }
    }
    if (drop.empty() && both)
      drop = {both->first, both->second};
    if (drop.empty())
      break;
    for (auto &job : drop)
      active.erase(job);
  }
  Names result;
  std::ranges::copy_if(jobs, std::back_inserter(result),
                       [&](auto &job) { return active.contains(job); });
  return result;
}
J localIndex(const File &path) {
  auto raw = bytes(path, 32u << 20);
  osea::source::Catalog::open(path);
  auto m = J::parse(raw);
  // Retained cells may predate the last rebuild. The listed binding sets are
  // strict subsets of the current one, so their cells remain valid.
  const auto &older = policy.at("compatibleBindings");
  const auto &index = m.at("bindingIndex");
  check(m.at("mapping") == policy.at("policy").at("mapping") &&
            m.at("scamin") == policy.at("policy").at("scamin") &&
            (index == digest(config / "bindings.json") ||
             std::find(older.begin(), older.end(), index) != older.end()),
        "unsupported catalog policy");
  if (m.contains("coastalPolicy"))
    check(m.at("sourceOrder").is_array() && !m.at("sourceOrder").empty() &&
              m.at("sourceInventory").is_object(),
          "missing source inventory");
  matchSeams(m.at("tiles"));
  auto field = "\"generation\":\"" + str(m, "generation") + "\",";
  auto pos = raw.find(field);
  check(pos != string::npos &&
            hash(raw.erase(pos, field.size())) == str(m, "generation"),
        "invalid generation");
  for (auto &[name, a] : m.at("assets").items()) {
    auto h = str(a, "sha256");
    check(h.size() == 64 &&
              h.find_first_not_of("0123456789abcdef") == string::npos &&
              name.starts_with(h + ".") &&
              one(name.substr(65), {"pack", "preservation.json", "preview.png",
                                    "measurements.json", "osm.pbf"}) &&
              a.at("bytes") > 0 && a.at("bytes") <= 128u << 20,
          "bad asset " + name);
  }
  return m;
}
// Repack a verified local dataset without consulting any network locations.
void repack(const File &src, const File &out) {
  auto cat = localIndex(src / "catalog.json");
  fs::create_directories(out);
  J assets = std::move(cat.at("assets"));
  cat["assets"] = J::object();
  for (auto &[name, a] : assets.items()) {
    auto path = src / name;
    check(fs::file_size(path) == a.at("bytes") &&
              digest(path) == str(a, "sha256"),
          "bad source asset " + name);
    if (!name.ends_with(".pack"))
      put(out, cat, name, bytes(path));
  }
  vector<J *> tiles;
  for (auto &t : cat.at("tiles"))
    tiles.push_back(&t);
  packTiles(out, cat, tiles, [&](const J &t, size_t length) {
    std::ifstream input(src / str(t, "pack"), std::ios::binary);
    string data(length, '\0');
    input.seekg(t.at("offset").get<std::streamoff>());
    check(bool(input.read(data.data(), length)), "short source pack");
    return data;
  });
  finish(out, cat);
  // Read back the new offsets through the independent index. Each input
  // slice already passed the decoder at generation time.
  for (auto &tile : osea::source::Catalog::open(out / "catalog.json").tiles) {
    std::ifstream input(tile.file, std::ios::binary);
    string data(tile.length, '\0');
    input.seekg(tile.offset);
    check(bool(input.read(data.data(), tile.length)) && hash(data) == tile.sha256,
          "repacked slice mismatch " + tile.id);
  }
}
} // namespace
void validateCatalog(const File &path) {
  auto m = localIndex(path);
  set<string> packs;
  for (auto &t : m.at("tiles")) {
    const auto &name = str(t, "pack");
    auto expected = url(area(t.at("bounds")), name);
    check(str(t, "url") == expected &&
              str(m.at("assets").at(name), "url") == expected &&
              t.at("state") == "available" &&
              m.at("sources").contains(str(t, "region")),
          "bad tile reference");
    packs.insert(name);
  }
  for (auto &[name, a] : m.at("assets").items())
    check(name.ends_with(".pack") ? packs.contains(name)
                                  : str(a, "url") == url(buildTag(), name),
          "bad asset location " + name);
}
// Exclude timestamps, upstream packaging, transport offsets and measurements
// only. A change in portrayal, coverage, attribution or tile bytes is material.
J content(J c) {
  for (auto k : {"generation", "sources", "sourceInventory", "assets",
                 "generatorRevision", "extractIndexSha256", "progress"})
    c.erase(k);
  for (auto &r : c.at("regions"))
    r.erase("inputs");
  for (auto &t : c.at("tiles"))
    for (auto k : {"offset", "url", "pack"})
      t.erase(k);
  return c;
}
bool publish(const Names &a) {
  if (a[0] == "unchanged" && a.size() == 3) {
    auto before = readJson(a[1]), after = readJson(a[2]);
    bool complete = after.contains("progress") &&
                    after.at("progress").value("complete", false) &&
                    !(before.contains("progress") &&
                      before.at("progress").value("complete", false));
    std::cout << (!complete && content(std::move(before)) ==
                                   content(std::move(after))
                      ? "yes"
                      : "no")
              << "\n";
    return true;
  }
  if (a[0] == "pack" && a.size() >= 3) {
    Product p(a[1], a[2]);
    for (auto &k : keys(p.cat.at("regions"))) {
      if (a.size() == 3 || std::find(a.begin() + 3, a.end(), k) != a.end())
        p.window(k);
      else
        p.cat["availability"][k] = "unbuilt";
    }
    p.pack();
  } else if (a[0] == "assemble" && a.size() == 4) {
    auto plan = readJson(a[1]);
    Names jobs = keys(plan.at("jobs"));
    if (plan.at("pilot").is_null() && cfg("europe").at("regions").contains("offshore"))
      jobs.push_back("offshore");
    Product p(a[2], a[3]);
    p.coastal(plan, jobs, "-", false);
    p.pack();
  } else if (a[0] == "batch" && a.size() >= 6) {
    Product p(a[2], a[3]);
    p.coastal(readJson(a[1]), Names(a.begin() + 5, a.end()), a[4], true);
    p.pack();
  } else if (a[0] == "compatible" && a.size() >= 5) {
    for (auto &job : compatible(readJson(a[1]), a[2], a[3], Names(a.begin() + 4, a.end())))
      std::cout << job << "\n";
  } else if (a[0] == "repack" && a.size() == 3)
    repack(a[1], a[2]);
  else if (a[0] == "validate" && a.size() == 2)
    validateCatalog(a[1]);
  else if (a[0] == "seal" && a.size() >= 3) {
    File out = a[1];
    auto path = out / "catalog.json";
    validateCatalog(path);
    auto old = out / (digest(path) + ".catalog.json");
    auto c = readJson(path);
    for (size_t i = 2; i < a.size(); ++i) {
      check(File(a[i]).filename() == a[i], "invalid attachment");
      auto data = bytes(out / a[i]);
      put(out, c, hash(data) + "." + a[i], data);
    }
    finish(out, c);
    if (old != out / (digest(path) + ".catalog.json"))
      fs::remove(old);
  } else
    return false;
  return true;
}
} // namespace chart
