// Copyright (c) 2026 Mikhail Grushinskiy
#include "columns.hpp"
#include <osea/index.hpp>
#include <queue>
#include <ranges>
#include <unordered_map>

namespace osea {
namespace {
constexpr double degree = std::numbers::pi / 180;
double metres(Point a, Point b) {
  const double x1 = a.lonE7 / 1e7 * degree, y1 = a.latE7 / 1e7 * degree;
  const double x2 = b.lonE7 / 1e7 * degree, y2 = b.latE7 / 1e7 * degree;
  const double sy = std::sin((y2 - y1) / 2), sx = std::sin((x2 - x1) / 2);
  const double h = sy * sy + std::cos(y1) * std::cos(y2) * sx * sx;
  return 2 * 6371008.8 * std::asin(std::min(1., std::sqrt(h)));
}
struct Square {
  Bytes bytes;
  Point origin;
};
Square open(const std::filesystem::path &file, unsigned kind, std::string_view digest) {
  Tile t;
  t.file = file;
  Limits limits;
  Input in(t, limits);
  require(digest.empty() || sha(in.get(0, in.size)) == digest, "index digest mismatch");
  auto header = in.get(0, 20);
  require(le(header.data()) == 0x4945534f && le(&header[4], 2) == 7 && le(&header[6], 2) == kind,
          "invalid OSEA 7 index");
  Square s;
  s.origin = {std::bit_cast<int32_t>(le(&header[8])), std::bit_cast<int32_t>(le(&header[12]))};
  require(s.origin.lonE7 % 150000000 == 0 && s.origin.latE7 % 150000000 == 0 &&
              std::abs(int64_t(s.origin.lonE7)) <= 1800000000 && std::abs(int64_t(s.origin.latE7)) <= 900000000,
          "invalid index square");
  const auto raw = le(&header[16]);
  require(raw <= limits.surfaceBytes && in.size > 20, "index limit");
  s.bytes = inflate(in, decoder(limits.windowLog, false).get(), 20, unsigned(in.size - 20), raw, {});
  return s;
}
struct Positions {
  Stream &x, &y;
  Point last, origin;
  Point next() {
    const auto lon = last.lonE7 + x.delta() * pointGrid, lat = last.latE7 + y.delta() * pointGrid;
    // Lines and places stay in their own square.
    require(lon >= origin.lonE7 && lon <= origin.lonE7 + 150000000ll && lat >= origin.latE7 &&
                lat <= origin.latE7 + 150000000ll, "index position outside square");
    return last = {int32_t(lon), int32_t(lat)};
  }
};
} // namespace

std::string foldName(std::string_view s) {
  // Base letters of U+00C0 to U+017F. A dot marks a letter spelled below.
  static constexpr std::string_view latin =
      "aaaaaa.ceeeeiiiidnooooo ouuuuy..aaaaaa.ceeeeiiiidnooooo ouuuuy.y"
      "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiii..jjkkklllllll"
      "lllnnnnnnnnnoooooo..rrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
  static_assert(latin.size() == 0x180 - 0xc0);
  std::string out;
  auto put = [&](uint32_t c) {
    if (c < 0x80) out += char(c);
    else if (c < 0x800) (out += char(0xc0 | c >> 6)) += char(0x80 | (c & 63));
    else if (c < 0x10000) ((out += char(0xe0 | c >> 12)) += char(0x80 | (c >> 6 & 63))) += char(0x80 | (c & 63));
    else (((out += char(0xf0 | c >> 18)) += char(0x80 | (c >> 12 & 63))) += char(0x80 | (c >> 6 & 63))) += char(0x80 | (c & 63));
  };
  for (size_t i = 0; i < s.size();) {
    const unsigned char lead = s[i++];
    uint32_t c = lead;
    if (lead >= 0xc0) {
      const unsigned more = lead >= 0xf0 ? 3 : lead >= 0xe0 ? 2 : 1;
      c = lead & (0x3f >> more);
      for (unsigned n = 0; n < more && i < s.size() && (s[i] & 0xc0) == 0x80; ++n) c = c << 6 | (s[i++] & 63);
    }
    if (c < 0x80) {
      if (c >= 'A' && c <= 'Z') c += 32;
      out += (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? char(c) : ' ';
    } else if (c == 0xe6 || c == 0xc6) out += "ae";
    else if (c == 0xdf) out += "ss";
    else if (c == 0xde || c == 0xfe) out += "th";
    else if (c == 0x132 || c == 0x133) out += "ij";
    else if (c == 0x152 || c == 0x153) out += "oe";
    else if (c >= 0xc0 && c < 0x180) out += latin[c - 0xc0];
    else if (c < 0xc0) out += ' ';
    else if (c >= 0x300 && c < 0x370) continue; // a separate accent
    else if (c >= 0x370 && c < 0x400) {
      static constexpr std::array<std::pair<uint16_t, uint16_t>, 20> accents{{
          {0x386, 0x3b1}, {0x388, 0x3b5}, {0x389, 0x3b7}, {0x38a, 0x3b9}, {0x38c, 0x3bf}, {0x38e, 0x3c5},
          {0x38f, 0x3c9}, {0x390, 0x3b9}, {0x3aa, 0x3b9}, {0x3ab, 0x3c5}, {0x3ac, 0x3b1}, {0x3ad, 0x3b5},
          {0x3ae, 0x3b7}, {0x3af, 0x3b9}, {0x3b0, 0x3c5}, {0x3c2, 0x3c3}, {0x3ca, 0x3b9}, {0x3cb, 0x3c5},
          {0x3cc, 0x3bf}, {0x3cd, 0x3c5}}};
      if (c == 0x3ce) c = 0x3c9;
      else if (auto it = std::ranges::find(accents, uint16_t(c), &std::pair<uint16_t, uint16_t>::first); it != accents.end()) c = it->second;
      else if (c >= 0x391 && c <= 0x3a9) c += 32;
      put(c);
    } else {
      if (c >= 0x410 && c <= 0x42f) c += 32;
      else if (c >= 0x400 && c <= 0x40f) c += 80;
      else if (c >= 0x460 && c < 0x530 && c % 2 == 0) ++c;
      if (c == 0x451) c = 0x435;
      if (c == 0x439) c = 0x438;
      if (c >= 0x2000 && c < 0x2070) c = ' ';
      put(c);
    }
  }
  std::string words;
  for (char c : out)
    if (c != ' ' || (!words.empty() && words.back() != ' ')) words += c;
  if (words.ends_with(' ')) words.pop_back();
  return words;
}

void NameIndex::add(const std::filesystem::path &file, std::string_view sha256) {
  enum { Strings = 1, Counts, Names, Classes, X, Y, Scales, Kinds, Numbers, End };
  const auto square = open(file, 1, sha256);
  Columns c(square.bytes, Limits{}.metadataBytes, End);
  auto stream = [&](unsigned id) -> Stream & { return c.column[id]; };
  Positions at{stream(X), stream(Y), square.origin, square.origin};
  std::vector<Place> added;
  std::vector<std::vector<std::string>> folded;
  uint64_t expected = 0;
  std::array<int64_t, 3> ids{};
  while (!stream(Counts).data.empty()) {
    c.spend(sizeof(Place));
    Place p;
    for (auto n = stream(Counts).number(64); n; --n) {
      const auto i = int64_t(expected) + stream(Names).delta();
      require(i >= 0, "bad string reference");
      p.names.push_back(c.copy(c.text(uint64_t(i))));
      expected = uint64_t(i) + 1;
    }
    require(!p.names.empty(), "place without a name");
    uint64_t number = 0;
    p.type = c.symbol<vocabulary::classNames>(stream(Classes), vocabulary::classById, &p.classCode, &number);
    if (p.type.empty()) p.type = "osea:Unknown-" + std::to_string(number);
    p.position = at.next();
    p.scale = unsigned(stream(Scales).number());
    const auto kind = stream(Kinds).number(3);
    if (kind < 3) {
      ids[kind] += stream(Numbers).delta(1ull << 40);
      require(ids[kind] >= 0, "invalid object number");
      p.object = "nwr"[kind] + std::to_string(ids[kind]);
    }
    auto &words = folded.emplace_back();
    for (auto &name : p.names) words.push_back(foldName(name));
    added.push_back(std::move(p));
  }
  c.finish();
  std::ranges::move(added, std::back_inserter(places_));
  std::ranges::move(folded, std::back_inserter(folded_));
}
std::vector<const Place *> NameIndex::search(std::string_view text, size_t limit,
                                             std::optional<Point> near) const {
  const auto query = foldName(text);
  std::vector<std::string_view> words;
  for (size_t i = 0; i < query.size();) {
    const auto end = std::min(query.find(' ', i), query.size());
    words.push_back(std::string_view(query).substr(i, end - i));
    i = end + 1;
  }
  struct Hit {
    unsigned rank;
    double distance;
    size_t index;
  };
  std::vector<Hit> hits;
  // Accept oconnell for O'Connell and saintmalo for Saint-Malo.
  auto joined = [](std::string s) {
    std::erase(s, ' ');
    return s;
  };
  const auto whole = joined(query);
  if (words.empty()) return {};
  for (size_t i = 0; i < places_.size(); ++i) {
    unsigned rank = 4;
    for (const auto &name : folded_[i]) {
      const bool all = std::ranges::all_of(words, [&](std::string_view word) {
        for (size_t at = name.find(word); at != name.npos; at = name.find(word, at + 1))
          if (!at || name[at - 1] == ' ') return true;
        return false;
      });
      if (all) rank = std::min(rank, name == query ? 0u : name.starts_with(query) ? 1u : 2u);
      else if (rank > 3 && whole.size() > 3 && name.find(' ') != name.npos && joined(name).starts_with(whole)) rank = 3;
    }
    if (rank < 4) hits.push_back({rank, near ? metres(*near, places_[i].position) : 0, i});
  }
  std::ranges::sort(hits, [&](const Hit &a, const Hit &b) {
    if (a.rank != b.rank) return a.rank < b.rank;
    if (a.distance != b.distance) return a.distance < b.distance;
    if (places_[a.index].scale != places_[b.index].scale) return places_[a.index].scale > places_[b.index].scale;
    return a.index < b.index;
  });
  std::vector<const Place *> result;
  for (const auto &hit : hits | std::views::take(limit)) result.push_back(&places_[hit.index]);
  return result;
}

void WaterwayGraph::add(const std::filesystem::path &file, std::string_view sha256) {
  enum { Strings = 1, NodeX, NodeY, TraitRows, From, To, EdgeTraits, Sizes, X, Y, End };
  const auto square = open(file, 2, sha256);
  Columns c(square.bytes, Limits{}.metadataBytes, End);
  auto stream = [&](unsigned id) -> Stream & { return c.column[id]; };
  std::vector<Traits> traits;
  for (auto &in = stream(TraitRows); !in.data.empty();) {
    c.spend(sizeof(Traits));
    Traits t;
    t.type = c.symbol<vocabulary::classNames>(in, vocabulary::classById);
    if (const auto name = in.number()) t.name = c.copy(c.text(name - 1));
    const auto flags = in.number();
    t.lock = flags & 1;
    t.closed = flags & 2;
    for (auto &limit : t.limits) limit = uint32_t(in.number());
    traits.push_back(std::move(t));
  }
  std::vector<Point> nodes;
  Positions corner{stream(NodeX), stream(NodeY), square.origin, square.origin};
  while (!stream(NodeX).data.empty()) {
    c.spend(sizeof(Point));
    nodes.push_back(corner.next());
  }
  std::vector<Edge> edges;
  int64_t from = 0;
  while (!stream(From).data.empty()) {
    c.spend(sizeof(Edge));
    Edge e;
    from += stream(From).delta();
    const auto to = from + stream(To).delta();
    require(from >= 0 && to >= 0 && uint64_t(from) < nodes.size() && uint64_t(to) < nodes.size(), "bad waterway node");
    e.from = uint32_t(from);
    e.to = uint32_t(to);
    e.traits = uint32_t(stream(EdgeTraits).number());
    require(e.traits < traits.size(), "bad waterway traits");
    e.points.push_back(nodes[e.from]);
    Positions step{stream(X), stream(Y), nodes[e.from], square.origin};
    const auto inner = stream(Sizes).number(c.budget);
    c.spend(inner * sizeof(Point));
    for (auto n = inner; n; --n) e.points.push_back(step.next());
    e.points.push_back(nodes[e.to]);
    for (size_t i = 1; i < e.points.size(); ++i) e.metres += metres(e.points[i - 1], e.points[i]);
    edges.push_back(std::move(e));
  }
  c.finish();
  // Everything is valid. Join the new square to the ones already here. Two
  // squares may round the point where a line crosses their common rim apart.
  std::vector<uint32_t> ids;
  for (const auto &p : nodes) {
    std::optional<uint32_t> known;
    if (p.lonE7 % 150000000 == 0 || p.latE7 % 150000000 == 0) {
      for (int d : {0, -10, 10, -20, 20})
        for (bool vertical : {p.lonE7 % 150000000 == 0, p.latE7 % 150000000 != 0})
          if (!known)
            if (auto it = rim_.find({p.lonE7 + (vertical ? 0 : d), p.latE7 + (vertical ? d : 0)}); it != rim_.end())
              known = it->second;
      if (!known) rim_[{p.lonE7, p.latE7}] = uint32_t(nodes_.size());
    }
    if (!known) {
      known = uint32_t(nodes_.size());
      nodes_.push_back(p);
      links_.emplace_back();
    }
    ids.push_back(*known);
  }
  const auto first = uint32_t(traits_.size());
  std::ranges::move(traits, std::back_inserter(traits_));
  for (auto &e : edges) {
    e.from = ids[e.from];
    e.to = ids[e.to];
    e.traits += first;
    links_[e.from].push_back(uint32_t(edges_.size()));
    links_[e.to].push_back(uint32_t(edges_.size()));
    edges_.push_back(std::move(e));
  }
}
// Metres within which two places on the network are the same junction.
constexpr double junction = 1;

bool WaterwayGraph::passes(const Edge &e, const Vessel &vessel) const {
  const std::array sizes{vessel.draught, vessel.beam, vessel.height, vessel.length};
  const auto &t = traits_[e.traits];
  if (t.closed) return false;
  for (int i = 0; i < 4; ++i)
    if (sizes[i] > 0 && t.limits[i] && sizes[i] * 100 > t.limits[i]) return false;
  return true;
}

std::optional<WaterwayGraph::Spot> WaterwayGraph::nearest(Point p, const Vessel &vessel, double reach) const {
  std::optional<Spot> best, usable;
  const double narrow = std::cos(p.latE7 / 1e7 * degree);
  const double margin = reach / 111000 * 1e7;
  for (size_t i = 0; i < edges_.size(); ++i) {
    const auto &points = edges_[i].points;
    if (traits_[edges_[i].traits].closed) continue;
    double along = 0;
    for (size_t s = 1; s < points.size(); ++s) {
      const auto a = points[s - 1], b = points[s];
      const double length = metres(a, b);
      if (std::min(a.latE7, b.latE7) <= p.latE7 + margin && std::max(a.latE7, b.latE7) >= p.latE7 - margin) {
        const double dx = (double(b.lonE7) - a.lonE7) * narrow, dy = double(b.latE7) - a.latE7;
        const double square = dx * dx + dy * dy;
        const double t = square > 0 ? std::clamp(((double(p.lonE7) - a.lonE7) * narrow * dx + (double(p.latE7) - a.latE7) * dy) / square, 0., 1.) : 0;
        const Point at{int32_t(std::lround(a.lonE7 + t * (double(b.lonE7) - a.lonE7))),
                       int32_t(std::lround(a.latE7 + t * (double(b.latE7) - a.latE7)))};
        const double distance = metres(p, at);
        if (distance <= reach) {
          const Spot spot{i, s, at, along + metres(a, at), distance};
          if (!best || distance < best->distance) best = spot;
          if ((!usable || distance < usable->distance) && passes(edges_[i], vessel)) usable = spot;
        }
      }
      along += length;
    }
  }
  // Waterways that meet at a junction are equally near. Take one that the
  // vessel can use.
  return usable && usable->distance <= best->distance + junction ? usable : best;
}
std::optional<Route> WaterwayGraph::route(Point from, Point to, const Vessel &vessel, double reach) const {
  const auto start = nearest(from, vessel, reach), goal = nearest(to, vessel, reach);
  if (!start || !goal) return {};
  const std::array sizes{vessel.draught, vessel.beam, vessel.height, vessel.length};
  const auto &first = edges_[start->edge], &last = edges_[goal->edge];
  if (!passes(first, vessel) || !passes(last, vessel)) return {};
  constexpr double never = std::numeric_limits<double>::infinity();
  std::unordered_map<uint32_t, std::pair<double, uint32_t>> best; // cost, edge that led here
  using Item = std::pair<double, uint32_t>;
  std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
  constexpr uint32_t origin = UINT32_MAX;
  auto push = [&](uint32_t node, double cost, uint32_t edge) {
    auto [it, fresh] = best.try_emplace(node, never, origin);
    if (cost < it->second.first) {
      it->second = {cost, edge};
      open.push({cost, node});
    }
  };
  push(first.from, start->along, origin);
  push(first.to, first.metres - start->along, origin);
  double found = never;
  std::optional<uint32_t> end;
  if (start->edge == goal->edge) found = std::abs(start->along - goal->along);
  while (!open.empty()) {
    const auto [cost, node] = open.top();
    open.pop();
    if (cost >= found) break;
    if (cost > best.at(node).first) continue;
    for (auto [at, rest] : {std::pair{last.from, goal->along}, {last.to, last.metres - goal->along}})
      if (node == at && cost + rest < found) {
        found = cost + rest;
        end = node;
      }
    for (auto i : links_[node]) {
      const auto &e = edges_[i];
      if (passes(e, vessel)) push(e.from == node ? e.to : e.from, cost + e.metres, i);
    }
  }
  if (found == never) return {};
  Route r;
  r.metres = found;
  std::optional<uint32_t> previous;
  auto leg = [&](const Edge &e, double length) {
    const auto &t = traits_[e.traits];
    for (int i = 0; i < 4; ++i)
      if (sizes[i] > 0 && !t.limits[i]) {
        r.unverifiedMetres += length;
        break;
      }
    // Rounding can leave a trace of a waterway that only touches the start.
    if (length < junction) return;
    if (r.legs.empty() || r.legs.back().name != t.name || r.legs.back().type != t.type)
      r.legs.push_back({t.name, t.type, 0});
    r.legs.back().metres += length;
    // One lock can consist of several edges.
    r.locks += t.lock && previous != e.traits;
    previous = e.traits;
  };
  auto put = [&](Point p) {
    if (r.points.empty() || r.points.back() != p) r.points.push_back(p);
  };
  put(start->point);
  if (!end) {
    if (start->along <= goal->along)
      for (auto s = start->segment; s < goal->segment; ++s) put(first.points[s]);
    else
      for (auto s = start->segment; s-- > goal->segment;) put(first.points[s]);
    leg(first, found);
    put(goal->point);
    return r;
  }
  std::vector<std::pair<uint32_t, uint32_t>> steps; // edge, node it leads to
  uint32_t node = *end;
  for (auto via = best.at(node).second; via != origin; via = best.at(node).second) {
    steps.push_back({via, node});
    node = edges_[via].from == node ? edges_[via].to : edges_[via].from;
  }
  // Leave the first edge towards the node where the path begins.
  const bool forward = node == first.to &&
                       (first.from != first.to || first.metres - start->along <= start->along);
  if (forward) for (auto s = start->segment; s < first.points.size(); ++s) put(first.points[s]);
  else for (auto s = start->segment; s-- > 0;) put(first.points[s]);
  leg(first, forward ? first.metres - start->along : start->along);
  for (const auto &[i, target] : steps | std::views::reverse) {
    const auto &e = edges_[i];
    if (e.to == target && e.from == node) for (auto p : e.points) put(p);
    else for (auto p : e.points | std::views::reverse) put(p);
    leg(e, e.metres);
    node = target;
  }
  const bool ahead = node == last.from && (last.from != last.to || goal->along <= last.metres - goal->along);
  if (ahead) for (size_t s = 0; s < goal->segment; ++s) put(last.points[s]);
  else for (auto s = last.points.size(); s-- > goal->segment;) put(last.points[s]);
  leg(last, ahead ? goal->along : last.metres - goal->along);
  put(goal->point);
  return r;
}
} // namespace osea
