// Copyright (c) 2026 Mikhail Grushinskiy
#include "pipeline.hpp"
#include <ctime>
#include <iomanip>
namespace chart {
string signature(const J &p) {
  return hash(serial(J::array({p, cfg("basemap").at("sha256")})));
}
namespace {
using Work = pair<Cell, Names>;
auto order(Cell c) {
  return std::tuple{int(floor(c[0] / 6.)), int(floor(c[1] / 6.)), c};
}
void unpack(const J &grid, auto emit) {
  for (auto &row : grid.at("coverage")) {
    Names names = row.at(0);
    check(!names.empty() && std::is_sorted(names.begin(), names.end()) &&
              std::adjacent_find(names.begin(), names.end()) == names.end(),
          "bad source group");
    for (auto &run : row.at(1)) {
      int y = run.at(0), x = run.at(1), end = run.at(2);
      check(y >= -360 && y < 360 && -720 <= x && x < end && end <= 720,
            "invalid coverage");
      for (; x < end; ++x)
        emit(Cell{x, y}, names);
    }
  }
}
J pinned(string pilot, string day) {
  auto coast = cfg("coast-grid"), inland = cfg("inland-grid"),
       p = cfg("coast"), ext = cfg("inland");
  check(coast.at("policySha256") == signature(p) &&
            inland.at("policySha256") == signature(ext),
        "regenerate coverage grid");
  auto urls = coast.at("urls");
  auto names = keys(urls);
  auto extra = keys(inland.at("urls"));
  names.insert(names.end(), extra.begin(), extra.end());
  urls.update(inland.at("urls"));
  p["sourceGroups"]["inland"] = ext.at("additionalSources");
  set<string> configured;
  for (auto &g : p.at("sourceGroups"))
    for (auto &name : g)
      configured.insert(name.get<string>());
  check(configured.size() == names.size() &&
            Names(configured.begin(), configured.end()) == keys(urls),
        "source configuration mismatch");
  set<Cell> seen;
  set<string> used;
  vector<Work> work;
  auto record = [&](Cell cell, const Names &inputs) {
    check(seen.insert(cell).second, "duplicate coverage");
    if (cell[1] < 300 && (pilot.empty() || std::ranges::find(inputs, pilot) != inputs.end())) {
      work.emplace_back(cell, inputs);
      used.insert(inputs.begin(), inputs.end());
    }
  };
  unpack(coast, record);
  unpack(inland, record);
  if (fs::exists(config / "inland-additions.json")) {
    auto additions = cfg("inland-additions");
    check(additions.at("policySha256") == signature(ext), "regenerate inland additions");
    if (additions.contains("destinationsSha256"))
      check(additions.at("destinationsSha256") ==
                digest(config / "inland-destinations.json"),
            "regenerate destination coverage");
    unpack(additions, [&](Cell c, const Names &inputs) {
      check(c[1] < 300 && std::ranges::all_of(inputs, [&](const string &n) {
                  return urls.contains(n);
                }), "unplanned inland inputs");
      record(c, inputs);
    });
  }
  auto required = [&](Cell cell) {
    check(seen.contains(cell), "missing inland/control window");
  };
  for (auto &view : ext.at("windows"))
    cells(view.get<Box>(), required);
  auto controls = cfg("europe");
  for (auto &[name, r] : controls.at("regions").items())
    if (name != "offshore")
      cells(r.at("view").get<Box>(), required);
  check(!work.empty() && (!pilot.empty() || configured == used),
        "empty plan or missing sources");
  J result = {{"routingFormat", 5},
              {"policy", p},
              {"translationSha256", digest(config / "translation.json")},
              {"bindingIndex", digest(config / "bindings.json")},
              {"roadMetres", controls.at("roadMetres")},
              {"shoreMetres", controls.at("shoreMetres")},
              {"indexSha256", coast.at("indexSha256")},
              {"inlandPolicySha256", inland.at("policySha256")},
              {"inlandIndexSha256", inland.at("indexSha256")},
              {"maxLatitude", 75},
              {"pilot", pilot.empty() ? J(nullptr) : J(pilot)}};
  if (fs::exists(config / "inland-additions.json"))
    result["inlandAdditionsSha256"] = digest(config / "inland-additions.json");
  for (auto &name : names)
    if (used.contains(name)) {
      string url = urls.at(name);
      check(url.starts_with("https://download.geofabrik.de/") &&
                url.ends_with("-latest.osm.pbf"),
            "unexpected upstream");
      url.replace(url.size() - 14, 6, day);
      result["sources"][name] = url;
      result["sourceOrder"].push_back(name);
    }
  // Optional independent maritime extract: the manifest binds an immutable
  // bulk snapshot to discovered cells. Leave source ordinals stable and use
  // the exact same source in adjoining padded cells.
  if (fs::exists(config / "supplemental.json")) {
    auto extra = cfg("supplemental");
    string name = "planet-maritime";
    string url = extra.at("url"), sha = extra.at("sha256");
    check(extra.at("schema") == 1 && extra.at("bounds") == J(Box{-45,15,75,75}) &&
              url.starts_with("https://") && url.ends_with(".osm.pbf") &&
              sha.size() == 64 && sha.find_first_not_of("0123456789abcdef") == string::npos &&
              !str(extra.at("ingest"), "date").empty(),
          "invalid supplementary snapshot");
    set<Cell> eligible;
    for (const auto &entry : extra.at("cells")) {
      Cell c = entry.at(0);
      check(c[0] >= -180 && c[0] < 300 && c[1] >= 60 && c[1] < 300 &&
                entry.at(1).get<unsigned>() >= 1 && entry.at(1).get<unsigned>() <= 3,
            "invalid supplementary cell");
      eligible.insert(c);
    }
    // The offshore control is published independently of regional sources.
    const auto offshore = controls.at("regions").at("offshore").at("view").get<Box>();
    cells(offshore, [&](Cell c) { eligible.erase(c); });
    if (pilot.empty() && !eligible.empty()) {
      map<Cell, size_t> byCell;
      for (size_t i = 0; i < work.size(); ++i) byCell.emplace(work[i].first, i);
      // Existing neighbours can need complete objects crossing their
      // boundary. New cells are sparse and require positive discovery evidence.
      set<Cell> padded = eligible;
      for (auto c : eligible)
        for (int dx = -1; dx <= 1; ++dx)
          for (int dy = -1; dy <= 1; ++dy) {
            Cell k{c[0] + dx, c[1] + dy};
            if (byCell.contains(k)) padded.insert(k);
          }
      for (auto c : padded) {
        if (auto it = byCell.find(c); it != byCell.end()) {
          auto &inputs = work[it->second].second;
          inputs.insert(std::lower_bound(inputs.begin(), inputs.end(), name), name);
        } else {
          // Regional water and island corrections can cross into a cell
          // discovered only by the maritime extract. Share edge neighbours'
          // inputs, without propagating them beyond the original grid.
          set<string> inputs{name};
          for (Cell d : {Cell{-1, 0}, Cell{1, 0}, Cell{0, -1}, Cell{0, 1}}) {
            auto adjacent = byCell.find({c[0] + d[0], c[1] + d[1]});
            if (adjacent == byCell.end()) continue;
            const auto &sources = work[adjacent->second].second;
            inputs.insert(sources.begin(), sources.end());
          }
          work.emplace_back(c, Names(inputs.begin(), inputs.end()));
        }
      }
      result["sources"][name] = url;
      result["sourceOrder"].push_back(name);
      result["supplemental"] = {{"name", name}, {"sha256", sha},
                                 {"date", extra.at("ingest").at("date")},
                                 {"manifestSha256", digest(config / "supplemental.json")}};
    }
  }
  std::sort(work.begin(), work.end(), [](auto &a, auto &b) {
    if (a.second.front() != b.second.front())
      return a.second.front() < b.second.front();
    return order(a.first) < order(b.first);
  });
  size_t workers = p.at("workers");
  check(workers && workers <= 256, "invalid worker count");
  size_t limit = pilot.empty() ? (work.size() + workers - 1) / workers : 12;
  for (size_t i = 0; i < work.size(); i += limit) {
    set<string> inputs;
    auto &job = result["jobs"][std::to_string(i / limit)];
    for (size_t j = i; j < std::min(i + limit, work.size()); ++j) {
      auto &[c, v] = work[j];
      inputs.insert(v.begin(), v.end());
      job["cells"].push_back({c, v});
    }
    job["inputs"] = inputs;
  }
  check(result.at("jobs").size() <= 256 && used.size() <= 256,
        "Actions matrix overflow");
  std::cerr << work.size() << " cells, " << used.size() << " sources\n";
  return result;
}
J regional(J plan) {
  set<Cell> coast;
  unpack(cfg("coast-grid"), [&](Cell c, auto &) { coast.insert(c); });
  set<Cell> inland;
  unpack(cfg("inland-grid"), [&](Cell c, auto &) { inland.insert(c); });
  set<Cell> added;
  if (fs::exists(config / "inland-additions.json"))
    unpack(cfg("inland-additions"), [&](Cell c, auto &) { added.insert(c); });
  map<pair<string, Names>, vector<Work>> groups;
  for (auto &job : plan.at("jobs"))
    for (auto &v : job.at("cells")) {
      Cell c = v[0];
      Names inputs = v[1], group = inputs;
      // Preserve the baseline job IDs and cell ordering when augmenting
      // existing cells. An independent source must not split a live region
      // during progressive publication.
      if (plan.contains("supplemental")) {
        auto supplement = str(plan.at("supplemental"), "name");
        if (coast.contains(c) || inland.contains(c) || added.contains(c))
          std::erase(group, supplement);
        else
          group = {supplement};
      }
      string prefix = coast.contains(c) ? "" : "inland-";
      if (added.contains(c))
        prefix = "inland-added-" + std::to_string(int(std::floor(c[0] / 4.))) +
                 "_" + std::to_string(int(std::floor(c[1] / 4.))) + "-";
      groups[{prefix, group}].push_back({c, inputs});
    }
  // Keep historical job numbering stable while removing the Arctic cells.
  // Empty placeholders preserve the original groups' 72-cell boundaries;
  // they are never routed, scheduled or published.
  auto placeholders = [&](Cell c, const Names &names) {
    if (c[1] >= 300 &&
        (plan.at("pilot").is_null() ||
         std::ranges::find(names, plan.at("pilot").get<string>()) != names.end()))
      groups[{coast.contains(c) ? "" : "inland-", names}].push_back({c, {}});
  };
  unpack(cfg("coast-grid"), placeholders);
  unpack(cfg("inland-grid"), placeholders);
  auto &jobs = plan["jobs"];
  jobs = J::object();
  for (auto &[group, items] : groups) {
    std::sort(items.begin(), items.end(),
              [](const Work &a, const Work &b) { return order(a.first) < order(b.first); });
    auto &[prefix, names] = group;
    for (size_t i = 0; i < items.size(); i += 72) {
      std::ostringstream key;
      key << prefix << join(names, "+") << "-" << std::setfill('0')
          << std::setw(3) << i / 72;
      J job = {{"cells", J::array()}};
      set<string> inputs;
      for (size_t j = i; j < std::min(items.size(), i + 72); ++j) {
        const auto &[cell, required] = items[j];
        if (required.empty()) continue;
        inputs.insert(required.begin(), required.end());
        job["cells"].push_back({cell, required});
      }
      if (inputs.empty()) continue;
      job["inputs"] = inputs;
      jobs[key.str()] = std::move(job);
    }
  }
  return plan;
}
// Measured on complete European builds: seconds of a machine for one megabyte
// of an extract, and for one megabyte of finished charts.
constexpr double extractRate = .113, chartRate = 1.65;
constexpr double usualCell = 350e3, usualExtract = 200e6;
// A plan can have full geographic coverage while still awaiting fresh data.
// Only exact, complete regions from this plan can be skipped.
J remaining(const J &plan, const File &catalog) {
  J live = {{"sources", J::object()}, {"tiles", J::array()}};
  if (catalog != "-") {
    validateCatalog(catalog);
    live = readJson(catalog);
  }
  auto identity = hash(serial(plan));
  const auto &sources = live.at("sources");
  auto current = [&](const string &key) {
    return sources.contains(key) && str(sources.at(key), "planSha256") == identity;
  };
  map<string, string> owners;
  map<string, double> lengths;
  for (auto &tile : live.at("tiles")) {
    owners.emplace(str(tile, "id"), str(tile, "region"));
    lengths.emplace(str(tile, "id"), tile.value("length", usualCell));
  }
  J done = J::object(), gaps = J::object(), costs = J::object();
  map<string, double> needs;
  map<string, size_t> priority;
  size_t missing = 0;
  for (auto &[key, job] : plan.at("jobs").items()) {
    auto region = "coast-" + key;
    bool complete = current(region);
    size_t absent = 0;
    double cost = 0;
    for (auto &entry : job.at("cells")) {
      Cell c = entry.at(0);
      auto it = owners.find(tileId(bounds(c[0], c[1])) + ".osea");
      cost += it == owners.end() ? usualCell : lengths.at(it->first);
      if (it == owners.end())
        ++absent;
      if (complete)
        check(it != owners.end() && it->second == region,
              "incomplete published region " + key);
    }
    if (complete) {
      done[key] = true;
      continue;
    }
    if (absent) {
      gaps[key] = absent;
      missing += absent;
    }
    costs[key] = std::llround(cost);
    for (string input : job.at("inputs")) {
      // The time from the end of this extract to the end of its slowest region.
      auto &rest = needs[input];
      rest = std::max(rest, chartRate * cost / 1e6);
      // Every input of a shared region is needed to close its gaps.
      // Count the missing cells only once in the catalog total above.
      if (absent)
        priority[input] += absent;
    }
  }
  if (current("offshore"))
    done["offshore"] = true;
  // Close gaps first. Then start with the extracts whose regions would
  // otherwise finish last.
  const auto inventory = live.value("sourceInventory", J::object());
  vector<std::tuple<size_t, double, string>> order;
  for (auto &[input, rest] : needs) {
    double bytes = usualExtract;
    if (auto it = inventory.find(input); it != inventory.end())
      bytes = it->value("bytes", bytes);
    order.emplace_back(priority[input], extractRate * bytes / 1e6 + rest, input);
  }
  std::ranges::stable_sort(order, [](auto &a, auto &b) {
    return std::tie(std::get<0>(a), std::get<1>(a)) > std::tie(std::get<0>(b), std::get<1>(b));
  });
  Names inputs;
  std::ranges::transform(order, std::back_inserter(inputs), [](auto &v) { return std::get<2>(v); });
  std::erase_if(priority, [](auto &v) { return !v.second; });
  return {{"inputs", inputs}, {"done", done}, {"gaps", gaps}, {"costs", costs},
          {"missingTiles", missing}, {"priorityInputs", priority.size()},
          {"regions", plan.at("jobs").size() + 1}};
}
void matrix(const J &plan) {
  if (auto path = std::getenv("GITHUB_OUTPUT")) {
    auto inputs = keys(plan.at("sources"));
    J workers = J::array();
    for (auto &[id, v] : plan.at("jobs").items())
      workers.push_back(
          {{"id", id},
           {"pattern",
            "pbf-@(" + join(v.at("inputs").get<Names>(), "|") + ")"}});
    std::ofstream f(path, std::ios::app);
    f << "inputs=" << J(inputs) << "\nworkers=" << workers << "\n";
    check(bool(f), "write matrix");
  }
}
} // namespace
bool planning(const Names &a) {
  if (a[0] == "remaining" && a.size() == 3) {
    std::cout << remaining(readJson(a[1]), a[2]) << "\n";
    return true;
  }
  if (a[0] == "ready" && a.size() == 6) {
    std::cout << schedule(readJson(a[1]), readJson(a[2]), readJson(a[3]),
                          std::stoul(a[4]), std::stoul(a[5]))
              << "\n";
    return true;
  }
  if (a[0] == "plan" && (a.size() == 3 || a.size() == 4)) {
    auto stamp = std::time(nullptr) - 2 * 86400;
    char day[7];
    std::strftime(day, sizeof(day), "%y%m%d", std::gmtime(&stamp));
    auto p = pinned(a.size() == 4 ? a[3] : "", day);
    // The producer records the generator code that shapes its tiles. A
    // code change then starts a new plan, so every region rebuilds even on
    // the day of an earlier run with the same dated sources.
    if (auto code = std::getenv("OSEA_GENERATOR_SHA256"); code && *code) {
      string digest = code;
      check(digest.size() == 64 &&
                digest.find_first_not_of("0123456789abcdef") == string::npos,
            "invalid generator digest");
      p["generatorSha256"] = digest;
    }
    matrix(p);
    save(a[1], serial(p));
    save(a[2], serial(regional(std::move(p))));
  } else if (a[0] == "regions" && a.size() == 3) {
    auto p = readJson(a[1]);
    check(p.value("routingFormat", 0) == 5,
          "incompatible routing format, rerun Coastal Europe before resuming");
    string url = *p.at("sources").begin();
    auto day = url.substr(url.size() - 14, 6);
    auto expected = pinned("", day);
    // A resume keeps the producer's code identity. Regions it completes
    // stay part of the same plan.
    if (p.contains("generatorSha256"))
      expected["generatorSha256"] = p.at("generatorSha256");
    check(day.find_first_not_of("0123456789") == string::npos && p == expected,
          "unexpected producer plan");
    save(a[2], serial(regional(std::move(p))));
  } else if (a[0] == "grid" && a.size() >= 4) {
    check(one(a[1], {"coast", "inland", "inland-additions"}), "unknown grid");
    grid(a[2], a[3], a[1] != "coast", vector<File>(a.begin() + 4, a.end()), a[1] == "inland-additions");
  } else if (a[0] == "discover" && a.size() == 3) {
    discover(a[1], a[2]);
  } else if (a[0] == "group" && a.size() >= 6) {
    auto plan = readJson(a[1]);
    auto base = basemap(a[2]);
    for (size_t i = 5; i < a.size(); ++i) {
      check(plan.at("jobs").contains(a[i]), "unplanned group");
      build(plan, a[i], a[2], a[3], a[4], 4, 15, base);
    }
  } else
    return false;
  return true;
}
} // namespace chart
namespace chart {
// Deal the regions whose extracts are ready to the free machines. The size of
// the previous charts predicts the work of a region. A machine gets at most a
// fair share of all work left, because nobody can take over what it still
// holds. A small region joins a machine that already reads the same extracts.
J schedule(const J &plan, const J &available, const J &work, size_t machines,
           size_t limit) {
  struct Hand {
    Names ids;
    set<string> inputs;
    size_t cells = 0;
    double cost = 0;
  };
  constexpr double workers = 16, smallestShare = 90e6;
  vector<Hand> hands;
  Names ready;
  double left = 0;
  const auto &scheduled = work.at("done");
  const auto &gaps = work.at("gaps");
  const auto costs = work.value("costs", J::object());
  auto &jobs = plan.at("jobs");
  auto cost = [&](auto &name) {
    return costs.value(name, usualCell * jobs.at(name).at("cells").size());
  };
  for (auto &[name, w] : jobs.items()) {
    if (scheduled.contains(name)) continue;
    left += cost(name);
    if (std::ranges::all_of(w.at("inputs"), [&](auto &k) {
          return available.contains("pbf-" + k.template get<string>());
        }))
      ready.push_back(name);
  }
  std::stable_sort(ready.begin(), ready.end(), [&](auto &a, auto &b) {
    return std::pair(gaps.value(a, 0), cost(a)) > std::pair(gaps.value(b, 0), cost(b));
  });
  const auto share = std::max(smallestShare, left / workers);
  for (auto &name : ready) {
    auto names = jobs.at(name).at("inputs").get<Names>();
    const auto size = cost(name);
    Hand *best = nullptr;
    std::pair<long, double> rank;
    if (hands.size() == machines || size < share / 8)
      for (auto &h : hands) {
        if (h.ids.size() >= limit || h.cost + size > share) continue;
        auto fresh = std::ranges::count_if(names, [&](auto &k) { return !h.inputs.contains(k); });
        if (std::pair next(long(fresh), h.cost); !best || next < rank)
          best = &h, rank = next;
      }
    if (!best) {
      if (hands.size() >= machines) continue;
      best = &hands.emplace_back();
    }
    best->inputs.insert(names.begin(), names.end());
    best->ids.push_back(name);
    best->cells += jobs.at(name).at("cells").size();
    best->cost += size;
  }
  J matrix = J::array();
  for (auto &h : hands) {
    J files = J::object();
    for (auto &key : h.inputs) {
      auto &item = available.at("pbf-" + key);
      files[key] = {{"id", item.at("id")}, {"digest", item.at("digest")}};
    }
    matrix.push_back({{"key", h.ids.front()},
                      {"members", h.ids},
                      {"cells", h.cells},
                      {"artifacts", files}});
  }
  return matrix;
}
} // namespace chart
