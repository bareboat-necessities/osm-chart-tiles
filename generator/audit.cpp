#include "pipeline.hpp"
namespace chart {
J validateReports(const J &reports) {
  J result = J::object();
  for (auto &[region, r] : reports.items()) {
    int64_t n = r.at("retained");
    for (auto &[reason, v] : r.at("rejections").items())
      if (reason != "unrelated")
        n += v.get<int64_t>();
    check(r.at("candidates") == n, "unaccounted candidates " + region);
    if (r.contains("mappedSource")) {
      auto keys = r.at("mappedSource");
      for (auto &[k, v] : r.at("unmappedPreserved").items())
        add(keys, k, v.get<int64_t>());
      check(keys == r.at("preserved"), "unaccounted source keys " + region);
    }
    add(result, "retained", r.at("retained"));
    add(result, "candidates", n);
    add(result, "missingReferences",
        r.at("rejections").value("missing-reference", 0));
  }
  return result;
}
J seams(Box b, const J &rows) {
  check(rows.size() == 20, "edge count");
  J values = J::object();
  for (auto &row : rows) {
    int lod = row.at(0);
    Cell a = row.at(1), z = row.at(2);
    string h = row.at(3);
    check(lod >= 0 && lod < 5 && h.size() == 64 &&
              h.find_first_not_of("0123456789abcdef") == string::npos,
          "bad signature");
    int axis = a[0] == z[0] ? 0 : 1, other = 1 - axis;
    int side = axis + (a[axis] == e7(b[axis]) ? 0 : 2);
    check(a[axis] == e7(b[side]) && z[axis] == a[axis] &&
              a[other] == e7(b[other]) && z[other] == e7(b[other + 2]),
          "unplanned edge");
    auto &slot = values[string(1, "WSEN"[side])][lod];
    check(slot.is_null(), "duplicate edge");
    slot = J::array({lod, h});
  }
  check(values.size() == 4, "missing edge");
  for (auto &side : values)
    side = hash(serial(side));
  return values;
}
void matchSeams(const J &tiles) {
  map<Cell, const J *> owners;
  for (auto &t : tiles) {
    Box b = t.at("bounds");
    Cell c{int(b[0] * 4), int(b[1] * 4)};
    check(b == bounds(c[0], c[1]) && owners.emplace(c, &t).second,
          "duplicate or misaligned cell");
    for (auto k : {"W", "E", "S", "N"})
      check(str(t.at("seams"), k).size() == 64, "missing seam");
  }
  for (auto &[c, t] : owners)
    for (int axis : {0, 1}) {
      Cell next = c;
      next[axis]++;
      auto it = owners.find(next);
      if (it == owners.end())
        continue;
      auto &u = *it->second;
      check(t->at("seams").at(axis ? "N" : "E") ==
                u.at("seams").at(axis ? "S" : "W"),
            "surface seam " + str(*t, "region") + " " + str(u, "region"));
    }
}
namespace {
J audit(File root) {
  auto file = root / "catalog.json";
  validateCatalog(file);
  auto cat = osea::Catalog::open(file);
  auto rows = readJson(file).at("tiles");
  J result;
  for (auto &[k, a] : cat.metadata.at("assets").items()) {
    check(fs::file_size(root / k) == a.at("bytes") &&
              digest(root / k) == str(a, "sha256"),
          "corrupt asset " + k);
    if (k.ends_with(".preservation.json")) {
      J reports = readJson(root / k);
      check(!result.contains("preservation") &&
                keys(reports) == keys(cat.metadata.at("sources")),
            "report coverage");
      result["preservation"] = validateReports(reports);
    }
  }
  check(result.contains("preservation"), "missing report");
  set<string> owners, information;
  map<string, pair<int, string>> identities;
  set<std::tuple<string, string, string>> links;
  auto &ladder = policy.at("ladder");
  for (size_t i = 0; i < cat.tiles.size(); ++i) {
    auto &t = cat.tiles[i];
    osea::verify(t);
    J edges = J::array();
    attest(t, edges);
    auto sig = seams(t.bounds, edges);
    check(!rows.at(i).contains("seams") || rows.at(i).at("seams") == sig,
          "surface evidence mismatch");
    rows.at(i)["seams"] = sig;
    osea::Query q;
    q.surfaces = false;
    auto s = osea::read(t, q, [&](osea::Feature &&f) {
      int scale = f.attributes.at("scaleMinimum");
      check(std::ranges::find(ladder, J(scale)) != ladder.end(),
            "nonstandard SCAMIN");
      J data = f.attributes;
      if (f.anchor)
        data["_anchor"] = {f.anchor->lonE7, f.anchor->latE7};
      auto id = std::make_pair(scale, hash(serial(data)));
      check(identities.emplace(f.id, id).first->second == id,
            "inconsistent fragments " + f.id);
      if (f.ownsSymbol) {
        check(f.anchor &&
                  owns(t.bounds,
                       {f.anchor->lonE7 / 1e7, f.anchor->latE7 / 1e7}) &&
                  owners.insert(f.id).second,
              "misplaced/duplicate symbol");
        for (int d : {6000, 25000, 50000, 150000, 500000})
          if (d <= scale)
            add(result["anchorsByScale"], std::to_string(d));
      }
      if (f.attributes.contains("osea:information"))
        for (auto &name : keys(f.attributes.at("osea:information")))
          information.insert(name);
      for (auto &link : f.associations)
        links.emplace(f.id, link.type, link.target);
    });
    check(s.features == rows.at(i).at("features"), "wrong feature count");
    add(result["counts"], "fragments", s.features);
  }
  matchSeams(rows);
  for (auto &[id, role, to] : links) {
    if (role == "AdditionalInformation")
      check(information.contains(to), "missing contact");
    else
      check(identities.at(id).first == identities.at(to).first,
            "uncoordinated scale");
  }
  auto &c = result["counts"];
  c["partitions"] = rows.size() * 5;
  c["logicalFeatures"] = identities.size();
  c["anchors"] = owners.size();
  c["directedLinks"] = links.size();
  c["informationRecords"] = information.size();
  result["generation"] = cat.metadata.at("generation");
  return result;
}
J compare(const J &a, const J &b) {
  J changes = {{"before", validateReports(a)},
               {"after", validateReports(b)},
               {"regions", J::object()}};
  for (auto &k : keys(a))
    if (!b.contains(k))
      changes["regions"][k]["coverage"] = "removed";
  for (auto &[k, r] : b.items()) {
    if (!a.contains(k)) {
      changes["regions"][k]["coverage"] = "added";
      continue;
    }
    auto &prev = a.at(k);
    J d;
    for (auto field : {"candidates", "retained"})
      if (r.at(field) != prev.at(field))
        d[field] = r.at(field).get<int64_t>() - prev.at(field).get<int64_t>();
    for (auto field :
         {"candidateFamilies", "families", "mapped", "mappedSource",
          "unmappedPreserved", "preserved", "unknown", "missingMandatory",
          "rejections", "excluded"}) {
      if (!r.contains(field) || !prev.contains(field))
        continue;
      auto counts = r.at(field);
      for (auto &[key, v] : prev.at(field).items())
        add(counts, key, -v.get<int64_t>());
      for (auto &[key, v] : counts.items())
        if (v != 0)
          d[field][key] = v;
    }
    if (!d.empty())
      changes["regions"][k] = std::move(d);
  }
  return changes;
}
} // namespace
bool extra(const Names &);
bool inspect(const Names &a) {
  if (a[0] == "audit" && a.size() == 2)
    std::cout << audit(a[1]) << "\n";
  else if (a[0] == "compare" && a.size() == 3)
    std::cout << compare(readJson(a[1]), readJson(a[2])) << "\n";
  else
    return extra(a);
  return true;
}
} // namespace chart
