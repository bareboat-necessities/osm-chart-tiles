// Copyright (c) 2026 Mikhail Grushinskiy
#include "../generator/index.hpp"
#include "../src/columns.hpp"
#include <osea/index.hpp>
#include <zstd.h>
// Build both index files from hand-made charts, then use them as a client.
namespace chart {
File config;
string sha(const void *data, size_t size) {
  osea::Sha256 digest;
  digest.update({static_cast<const uint8_t *>(data), size});
  return digest.hex();
}
std::optional<double> tagMetres(const string &s) {
  return s.empty() ? std::nullopt : std::optional(std::stod(s));
}
} // namespace chart
using namespace osea;
void check(bool ok, int line = __builtin_LINE()) {
  if (!ok) throw std::runtime_error("index test failed at line " + std::to_string(line));
}
Feature row(const char *id, const char *type, Json tags, std::vector<Point> points, bool owner = true) {
  Feature f;
  f.id = std::string(id) + "/" + type;
  f.type = type;
  f.attributes = Json::object();
  f.source = std::move(tags);
  f.ownsSymbol = owner;
  f.geometry = {{points.size() > 1 ? Path::line : Path::point, points}};
  if (owner) f.anchor = points.front();
  return f;
}
int main(int argc, char **argv) try {
  check(argc == 2);
  const std::filesystem::path dir = std::filesystem::path(argv[1]) / "index-files";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directory(dir);
  Json manifest = {{"assets", Json::object()}, {"releases", {{"charts", "https://example.org/tiles-"}}}};
  auto file = [&](const char *kind, const char *square) {
    std::filesystem::path found;
    for (auto &[name, a] : manifest.at("assets").items())
      if (a.at("kind") == kind && a.at("square") == square) {
        check(found.empty() && a.at("url") == "https://example.org/tiles-" + std::string(square) + "/" + name);
        found = dir / name;
      }
    check(!found.empty());
    return found;
  };
  constexpr int32_t y = 520000000;
  auto at = [](int32_t x, int32_t north = 0) { return Point{x * 10000, y + north * 10000}; };
  chart::SquareIndex west, east;
  west.collect({
      row("n1", "FogSignal", {{"name", "Île d'Yeu"}}, {at(100)}),
      row("n1", "LightAllAround", {{"name", "Île d'Yeu"}}, {at(100)}, false),
      row("n2", "LandRegion", {{"name", "Ærøskøbing"}, {"name:en", "Aeroe Town"}, {"alt_name", "Old; New"}, {"scale", 1}}, {at(200)}),
      row("n3", "LandRegion", {{"name", "Πειραιάς"}}, {at(300)}),
      row("n4", "LandRegion", {{"name", "Йошкар Ёлка"}}, {at(400)}),
      row("ne/seas/1", "SeaAreaNamedWaterArea", {{"name", "North Sea"}}, {at(500)}),
      row("ne/seas/2", "SeaAreaNamedWaterArea", {{"name", "North Sea"}}, {at(900)}),
      row("n5", "Bridge", {{"name", "Long Bridge"}}, {at(600)}),
      row("n6", "Bridge", {{"name", "Long Bridge"}}, {at(601)}),
      row("n7", "Bridge", {{"name", "Long Bridge"}}, {at(700)}),
      row("n8", "Building", {{"name", "Long House"}}, {at(600)}),
      row("n9", "Wreck", {{"name", "Elsewhere"}}, {at(610)}, false),
  }, 4, 1000);
  // Two rivers meet at x=14900. One has a lock and a low bridge.
  west.collect({
      row("w1", "River", {{"name", "South"}, {"maxdraft", "2.5"}}, {at(14000), at(14500, -100), at(14900)}),
      row("w2", "Canal", {{"name", "North"}}, {at(14000), at(14400, 50)}),
      row("w3", "Canal", {{"name", "North"}, {"lock", "yes"}}, {at(14400, 50), at(14410, 50)}),
      row("w3", "LockBasin", {{"name", "North"}, {"lock", "yes"}}, {at(14400, 50), at(14410, 50)}),
      row("w4", "Canal", {{"name", "North"}}, {at(14410, 50), at(14900)}),
      row("w5", "River", {{"name", "Joined"}}, {at(14900), {150000000, y + 7}}),
      row("w6", "Canal", {{"boat", "no"}}, {at(14000), at(14900)}),
      row("w7", "Canal", {}, {at(13000), at(13100), at(13100, 100), at(13000)}),
  }, 4, 1000);
  // Neighbouring cells round their common edge apart.
  west.collect({row("w8", "River", {}, {at(12000), {122500000, y + 14}}),
                row("w9", "River", {}, {{122500000, y - 4}, at(12500)})}, 4, 1000);
  auto bridge = row("w10", "SpanFixed", {}, {at(14600, 0), at(14600, 60)});
  bridge.attributes["verticalClearanceFixed"]["verticalClearanceValue"] = 6.5;
  west.collect({bridge}, 4, 1000);
  east.collect({row("w5", "River", {{"name", "Joined"}}, {{150000000, y - 6}, at(15500)})}, 4, 1000);
  // A limit for boats counts instead of the general one, a lock also has its own.
  west.collect({row("w11", "Canal", {{"name", "Boats"}, {"maxwidth", "9"}, {"maxwidth:boat", "4"}, {"maxlength", "30"},
                                     {"maxlength:boat", "12"}, {"maxheight", "2"}, {"maxheight:boat", "5"}}, {at(11000), at(11100)}),
                row("w12", "LockBasin", {{"name", "Gate"}, {"lock", "yes"}, {"maxwidth", "8"}, {"lock:width", "6"},
                                         {"lock:length", "20"}}, {at(11300), at(11400)})}, 4, 1000);
  west.write(manifest, dir, {0, 45, 15, 60});
  east.write(manifest, dir, {15, 45, 30, 60});
  check(manifest.at("assets").size() == 4);

  check(foldName("  Île d'Yeu (Port-Joinville) ") == "ile d yeu port joinville" && foldName("ŁÓDŹ Straße Œuvre") == "lodz strasse oeuvre");
  check(foldName("ΠΕΙΡΑΙΆΣ") == foldName("Πειραιάς") && foldName("ЙОШКАР") == "иошкар");
  NameIndex names;
  names.add(file("names", "n45-e0"));
  auto first = [&](const char *text, std::optional<Point> near = {}) {
    const auto hits = names.search(text, 20, near);
    return hits.empty() ? std::string() : hits.front()->object + "/" + hits.front()->type;
  };
  check(first("ile d'ye") == "n1/LightAllAround" && first("iledyeu") == first("ile") && first("yeu") == first("ILE"));
  check(first("aeroskobing") == "n2/LandRegion" && first("new") == first("aeroe town") && names.search("roskob").empty());
  check(names.search("aeroskobing").front()->names == std::vector<std::string>{"Ærøskøbing", "Aeroe Town", "Old", "New"});
  check(first("Πειραιας") == "n3/LandRegion" && first("елка") == "n4/LandRegion");
  check(names.search("north sea").size() == 2 && names.search("north sea", 1).size() == 1 && first("north s") == "/SeaAreaNamedWaterArea" && first("north").ends_with("/Canal"));
  check(names.search("sea", 20, at(890)).front()->position == at(900));
  // One of the two spans a hundred metres apart, and the other bridge.
  check(names.search("long").size() == 2 && first("bridge long", at(700)) == "n7/Bridge" && names.search("elsewhere").empty());
  check(names.search("").empty() && names.search("-").empty());

  WaterwayGraph graph;
  graph.add(file("waterways", "n45-e0"));
  check(!graph.route(at(14000), at(15400)));
  graph.add(file("waterways", "n45-e15"));
  auto legs = [](const Route &r) {
    std::string s;
    for (auto &leg : r.legs) s += (s.empty() ? "" : ">") + leg.name;
    return s;
  };
  auto fits = [&](int x, Vessel v) { return graph.route(at(x + 10), at(x + 90), v).has_value(); };
  check(fits(11000, {.beam = 3.9}) && !fits(11000, {.beam = 4.1}) && fits(11000, {.length = 11.9}) && !fits(11000, {.length = 12.1}));
  check(fits(11000, {.height = 4.9}) && !fits(11000, {.height = 5.1}));
  check(fits(11300, {.beam = 5.9}) && !fits(11300, {.beam = 6.1}) && !fits(11300, {.length = 21}));
  // The canal is shorter. A deep vessel, or a tall one, must choose.
  const auto start = at(14000), end = at(15400);
  const auto shortest = graph.route(start, end);
  check(shortest && legs(*shortest) == "North>Joined" && shortest->locks == 1 && !shortest->unverifiedMetres);
  check(shortest->points.front() == start && shortest->points.back().lonE7 == end.lonE7);
  // 1.4 degrees of longitude at 52 N are about 95.8 km.
  check(shortest->metres > 95700 && shortest->metres < 97000);
  Vessel tall{.height = 7}, deep{.draught = 3}, both{3, 0, 7, 0};
  check(legs(*graph.route(start, end, tall)) == "South>Joined" && graph.route(start, end, tall)->locks == 0);
  // Rounding must not add a leg on a waterway that only touches the start, nor
  // refuse a start where a closed way meets an open one.
  for (int offset : {-40, 0, 40}) {
    check(legs(*graph.route({start.lonE7, start.latE7 + offset}, end, tall)) == "South>Joined");
    const auto junction = graph.route({at(14900).lonE7 - offset, at(14900).latE7 + offset}, end, tall);
    check(junction && legs(*junction) == "Joined");
  }
  const auto unknown = graph.route(start, end, deep);
  check(legs(*unknown) == "North>Joined" && std::abs(unknown->unverifiedMetres - unknown->metres) < 1);
  check(!graph.route(start, end, both));
  const auto back = graph.route(end, start);
  check(back && std::abs(back->metres - shortest->metres) < .1 && legs(*back) == "Joined>North");
  // The total covers a trace at the start that is too short for a leg.
  const auto trace = graph.route({at(14900).lonE7 - 40, at(14900).latE7}, end, Vessel{.beam = 1});
  check(trace && legs(*trace) == "Joined" && std::abs(trace->unverifiedMetres - trace->metres) < 1e-6);
  // Part of one line, in both directions.
  const auto part = graph.route(at(15100), at(15300)), reverse = graph.route(at(15300), at(15100));
  check(part && reverse && part->points.size() == 2 && std::abs(part->metres - reverse->metres) < .1);
  // Across the edge of two cells, around a ring, and out of reach.
  check(graph.route(at(12000), at(12500)).has_value() && graph.route(at(13050), at(13100, 50)).has_value());
  check(!graph.route(at(12000), at(14000)) && !graph.route(at(14450, 500), end) && graph.route(at(14450, 500), end, {}, 60000));

  // OSM numbers add up from steps. A sum out of range must not pass for one.
  check(identity(INT64_MAX, 0) == INT64_MAX && identity(INT64_MAX, -INT64_MAX) == 0 && identity(3, -3) == 0);
  for (auto [base, step] : {std::pair<int64_t, int64_t>{INT64_MAX, 1}, {INT64_MAX, INT64_MAX}, {0, -1}, {5, INT64_MIN}}) {
    bool refused = false;
    try {
      identity(base, step);
    } catch (const std::exception &) {
      refused = true;
    }
    check(refused);
  }
  // The catalog's digest can be checked on the way.
  {
    std::ifstream in(file("names", "n45-e0"), std::ios::binary);
    const std::string bytes(std::istreambuf_iterator<char>(in), {});
    const auto digest = chart::sha(bytes.data(), bytes.size());
    NameIndex checked;
    checked.add(file("names", "n45-e0"), digest);
    check(checked.places().size() == names.places().size());
    bool refused = false;
    try {
      checked.add(file("names", "n45-e0"), std::string(64, '0'));
    } catch (const std::exception &) {
      refused = true;
    }
    check(refused && checked.places().size() == names.places().size());
  }
  // A later producer may add columns that a reader can skip, and classes.
  {
    auto var = [](std::string &s, uint64_t n) {
      for (; n >= 128; n >>= 7) s += char(n | 128);
      s += char(n);
    };
    auto save = [&](unsigned kind, std::vector<std::pair<unsigned, std::string>> columns) {
      std::string body, bytes = "OSEI";
      for (auto &[tag, data] : columns) {
        var(body, tag);
        var(body, data.size());
        body += data;
      }
      std::string packed(ZSTD_compressBound(body.size()), 0);
      packed.resize(ZSTD_compress(packed.data(), packed.size(), body.data(), body.size(), 1));
      auto put = [&](uint32_t n, int size) { while (size--) bytes += char(n), n >>= 8; };
      put(7, 2), put(kind, 2), put(0, 4), put(450000000, 4), put(body.size(), 4);
      const auto path = dir / "later";
      std::ofstream(path, std::ios::binary) << bytes << packed;
      return path;
    };
    std::string later;
    var(later, 2000);
    const std::string zero(1, 0), one(1, 1);
    std::vector<std::pair<unsigned, std::string>> place{
        {1 << 1 | 1, std::string("\3New", 4)}, {2 << 1 | 1, one}, {3 << 1 | 1, zero}, {4 << 1 | 1, later},
        {5 << 1 | 1, zero}, {6 << 1 | 1, zero}, {7 << 1 | 1, zero}, {8 << 1 | 1, zero}, {9 << 1 | 1, std::string(1, 14)}};
    auto accepted = [&](unsigned kind, unsigned tag) {
      auto columns = kind == 1 ? place : std::vector<std::pair<unsigned, std::string>>{};
      columns.push_back({tag, "later"});
      const auto path = save(kind, columns);
      try {
        if (kind == 2) return WaterwayGraph().add(path), true;
        NameIndex index;
        index.add(path);
        const auto &p = index.places().at(0);
        check(p.type == "osea:Unknown-2000" && p.object == "n7" && p.names.front() == "New");
        return true;
      } catch (const std::exception &) {
        return false;
      }
    };
    // Column numbers that only a chart frame knows are new here.
    for (unsigned id : {10u, 12u, 40u}) check(accepted(1, id << 1) && !accepted(1, id << 1 | 1));
    for (unsigned id : {11u, 12u, 40u}) check(accepted(2, id << 1) && !accepted(2, id << 1 | 1));
  }
  // A damaged file changes nothing.
  const auto nodes = graph.nodes();
  const auto damaged = dir / "damaged";
  auto refuse = [&](auto change, const char *kind) {
    std::ifstream in(file(kind, "n45-e0"), std::ios::binary);
    std::string bytes(std::istreambuf_iterator<char>(in), {});
    change(bytes);
    std::ofstream(damaged, std::ios::binary) << bytes;
    for (int kindOfIndex : {0, 1}) {
      try {
        if (kindOfIndex) names.add(damaged);
        else graph.add(damaged);
      } catch (const std::exception &) {
        continue;
      }
      check(false);
    }
  };
  for (const char *kind : {"names", "waterways"}) {
    refuse([](std::string &s) { s.pop_back(); }, kind);
    refuse([](std::string &s) { s[s.size() / 2] ^= 1; }, kind);
    refuse([](std::string &s) { s[4] = 6; }, kind);
    refuse([](std::string &s) { s[6] = 3; }, kind);
    refuse([](std::string &s) { s[8] ^= 1; }, kind);
  }
  check(graph.nodes() == nodes);

  // A dense square must keep its aliases, object IDs and positions when
  // the sorted names no longer fit in one reader frame.
  chart::SquareIndex dense;
  constexpr int count = 11000;
  for (int i = 0; i < count; ++i) {
    auto &place = dense.named["n" + std::to_string(i)];
    place.owned = true;
    place.type = "Berth";
    place.position = {i * 1000, 500000000};
    place.names.push_back("Berth " + std::to_string(i));
    for (int j = 0; j < 7; ++j)
      place.names.emplace_back(190, char('a' + j));
  }
  manifest["assets"].clear();
  dense.write(manifest, dir, {0, 45, 15, 60});
  check(manifest.at("assets").size() > 1);
  NameIndex joined;
  for (const auto &[name, a] : manifest.at("assets").items()) {
    check(a.at("kind") == "names" && a.at("square") == "n45-e0");
    joined.add(dir / name, a.at("sha256").get<std::string>());
  }
  check(joined.places().size() == count);
  for (const auto &p : joined.places()) {
    const auto &expected = dense.named.at(p.object);
    check(p.names == expected.names && p.position == expected.position && p.type == expected.type);
    dense.named.erase(p.object);
  }
  check(dense.named.empty());
  std::filesystem::remove_all(dir);
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
