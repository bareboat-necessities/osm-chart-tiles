// Copyright (c) 2026 Mikhail Grushinskiy
#include "bands.hpp"
#include <osea/signature.hpp>
#include <openssl/pem.h>
#include <zstd.h>
// The build record keeps every check and its evidence. Charts only need to
// be found, fetched and attributed, so clients get a catalog of their own.
namespace chart {
namespace {
constexpr size_t depthLimit = 32u << 20;
Bytes load(const File &file) {
  std::ifstream in(file, std::ios::binary);
  check(in.good(), "cannot open " + file.string());
  return Bytes(std::istreambuf_iterator<char>(in), {});
}
// A skippable Zstandard frame after the catalog holds the signature, so the
// file stays one download and any Zstandard tool can still read it.
void sign(Bytes &data, const File &keyFile) {
  struct Close {
    void operator()(FILE *f) const { std::fclose(f); }
  };
  std::unique_ptr<FILE, Close> in(std::fopen(keyFile.c_str(), "r"));
  check(bool(in), "cannot open the signing key");
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(PEM_read_PrivateKey(in.get(), nullptr, nullptr, nullptr), EVP_PKEY_free);
  std::array<uint8_t, 32> open{};
  std::array<uint8_t, 64> signature{};
  size_t n = open.size(), length = signature.size();
  check(key && EVP_PKEY_id(key.get()) == EVP_PKEY_ED25519 && EVP_PKEY_get_raw_public_key(key.get(), open.data(), &n) == 1 && n == open.size(),
        "the signing key is not an Ed25519 key");
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  check(ctx && EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
            EVP_DigestSign(ctx.get(), signature.data(), &length, data.data(), data.size()) == 1 && length == signature.size(),
        "cannot sign the catalog");
  for (uint8_t b : {0x5e, 0x2a, 0x4d, 0x18, 104, 0, 0, 0, int('O'), int('S'), int('E'), int('A'), 1, 0, 0, 0}) data.push_back(b);
  data.insert(data.end(), open.begin(), open.end());
  data.insert(data.end(), signature.begin(), signature.end());
}
} // namespace

void clientCatalog(const File &index, const File &out, const File &key) {
  osea::Catalog::open(index);
  const auto record = readJson(index);
  check(!record.value("localEvaluation", false), "a local evaluation cannot be published");
  fs::create_directories(out);
  J cat = J::object();
  for (auto name : {"format", "schema", "generation", "releases", "publicBounds", "bands", "coveragePolicy", "profile",
                    "attribution", "coverage", "sourceCatalogSHA256", "sourceCellCount", "hydrography", "targetFC",
                    "fcVerified", "mapping", "scamin", "maxLatitude", "detailSurface", "broadSurface"})
    if (record.contains(name)) cat[name] = record.at(name);
  const auto inventory = record.value("sourceInventory", J::object());
  for (const auto &[name, source] : inventory.items())
    if (source.contains("date")) cat["sourceDates"][name] = source.at("date");
  // A client can use an unfinished release, but must not take it for a whole region.
  if (!record.value("progress", J::object()).value("complete", true)) cat["progress"] = {{"complete", false}};
  cat["assets"] = J::object();
  for (const auto &[name, a] : record.at("assets").items()) {
    auto &slim = cat["assets"][name];
    slim = a;
    const auto url = str(a, "url");
    const auto end = url.rfind('/'), prefix = str(record.at("releases"), "charts").size();
    slim["square"] = url.substr(prefix, end - prefix);
    slim.erase("url");
  }
  // Depth companions of one square share a few larger files.
  struct Group {
    Bytes data;
    map<string, size_t> offsets;
    vector<size_t> rows;
  };
  map<string, Group> groups;
  auto &tiles = cat["tiles"] = J::array();
  auto flush = [&](const string &square, Group &g) {
    if (g.data.empty()) return;
    const auto digest = hash(g.data), name = digest + ".depth";
    save(out / name, g.data);
    cat["assets"][name] = {{"kind", "depth"}, {"square", square}, {"sha256", digest}, {"bytes", g.data.size()}};
    for (auto i : g.rows) tiles[i]["depth"]["pack"] = name;
    g = {};
  };
  for (const auto &row : record.at("tiles")) {
    const auto bounds = osea::tileIdentity(row.at("id")).bounds;
    J slim = {{"id", row.at("id")}, {"pack", row.at("pack")}, {"length", row.at("length")},
              {"features", row.at("features")}, {"sha256", row.at("sha256")}};
    if (row.at("display") != J(bounds)) slim["display"] = row.at("display");
    if (row.contains("depth")) {
      const auto &depth = row.at("depth");
      const auto digest = str(depth, "sha256");
      map<string, string> sources;
      if (depth.contains("sources")) sources = depth.at("sources").get<map<string, string>>();
      else sources[depth.at("source")] = depth.at("datum");
      slim["depth"] = {{"sha256", digest}, {"bytes", depth.at("bytes")}, {"sources", J::array()}};
      for (const auto &[id, datum] : sources) {
        check(record.at("hydrography").at(id).at("datum") == datum, "depth datum differs from its source");
        slim["depth"]["sources"].push_back(id);
      }
      const auto square = osea::packSquare(bounds);
      auto &g = groups[square];
      const auto size = depth.at("bytes").get<size_t>();
      if (!g.offsets.contains(digest) && g.data.size() + size > depthLimit) flush(square, g);
      auto [it, fresh] = g.offsets.emplace(digest, g.data.size());
      if (fresh) {
        const auto data = load(index.parent_path() / (digest + ".depth.pack"));
        check(data.size() == size && hash(data) == digest, "corrupt depth companion of " + str(row, "id"));
        g.data.insert(g.data.end(), data.begin(), data.end());
      }
      slim["depth"]["offset"] = it->second;
      g.rows.push_back(tiles.size());
    }
    tiles.push_back(std::move(slim));
  }
  for (auto &[square, g] : groups) flush(square, g);
  const auto text = serial(cat);
  std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> zstd(ZSTD_createCCtx(), ZSTD_freeCCtx);
  ZSTD_CCtx_setParameter(zstd.get(), ZSTD_c_compressionLevel, 19);
  ZSTD_CCtx_setParameter(zstd.get(), ZSTD_c_checksumFlag, 1);
  Bytes data(ZSTD_compressBound(text.size()));
  const auto size = ZSTD_compress2(zstd.get(), data.data(), data.size(), text.data(), text.size());
  check(!ZSTD_isError(size), "cannot compress the catalog");
  data.resize(size);
  if (!key.empty()) sign(data, key);
  const auto immutable = out / (hash(data) + ".charts.json.zst");
  save(immutable, data);
  if (!key.empty()) {
    osea::PublicKey mine;
    std::copy_n(data.end() - 96, mine.size(), mine.begin());
    check(osea::signedBy(immutable, std::span(&mine, 1)), "the catalog signature does not verify");
  }
  // Both forms have to describe the same charts and the same depths.
  const auto a = osea::Catalog::open(index), b = osea::Catalog::open(immutable);
  check(a.tiles.size() == b.tiles.size(), "sealed catalog lost charts");
  for (size_t i = 0; i < a.tiles.size(); ++i) {
    const auto &x = a.tiles[i], &y = b.tiles[i];
    check(x.id == y.id && x.sha256 == y.sha256 && x.offset == y.offset && x.length == y.length && x.display == y.display &&
              x.featureCount == y.featureCount && x.file.filename() == y.file.filename() && x.depthSha256 == y.depthSha256 &&
              x.depthSource == y.depthSource && x.depthDatum == y.depthDatum && x.depthBytes == y.depthBytes,
          "sealed catalog changed " + x.id);
  }
  b.verifyDepths();
  save(out / "charts.json.zst", data);
  std::cout << "Sealed " << tiles.size() << " charts, catalog " << data.size() << " bytes, " << groups.size() << " depth squares\n";
}

} // namespace chart
