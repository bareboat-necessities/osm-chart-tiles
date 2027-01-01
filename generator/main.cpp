// Copyright (c) 2026 Mikhail Grushinskiy
#include "pipeline.hpp"
#include "bands.hpp"
#include <charconv>
namespace chart {
File config;
}
int main(int argc, char **argv) try {
  using namespace chart;
  config = std::getenv("OSEA_CONFIG") ? std::getenv("OSEA_CONFIG") : "config";
  if (!fs::exists(config / "translation.json"))
    config = fs::canonical("/proc/self/exe").parent_path().parent_path() /
             "share/osea";
  policy = readJson(config / "translation.json");
  bindings = readJson(config / "bindings.json");
  string cmd = argc > 1 ? argv[1] : "";
  auto number = [](std::string_view value) {
    unsigned result{};
    auto end = value.data() + value.size();
    auto parsed = std::from_chars(value.data(), end, result);
    check(parsed.ec == std::errc{} && parsed.ptr == end, "invalid band argument");
    return result;
  };
  if (cmd == "bands" && (argc == 5 || argc == 6 || argc == 8)) {
    BandPart part;
    if (argc == 8) part = {number(argv[6]), number(argv[7])};
    publishBands(argv[2], argv[3], argv[4], argc >= 6 ? number(argv[5]) : 4, part);
  } else if (cmd == "band-inputs" && argc == 5)
    bandInputs(argv[2], {number(argv[3]), number(argv[4])});
  else if (cmd == "join-bands" && argc >= 6)
    joinBands(argv[2], argv[3], vector<File>(argv + 4, argv + argc));
  else if (cmd == "client-catalog" && (argc == 4 || argc == 5))
    clientCatalog(argv[2], argv[3], argc == 5 ? argv[4] : "");
  else if (cmd == "validate-bands" && argc == 3)
    osea::Catalog::open(argv[2]);
  else if (cmd == "route" && argc == 6)
    route(readJson(argv[2]), argv[3], argv[4], argv[5]);
  else if (cmd == "build" && argc >= 7) {
    unsigned count = argc > 7 ? std::stoul(argv[7]) : 1;
    int level = argc > 8 ? std::stoi(argv[8]) : 15;
    check(count >= 1 && count <= 8 && level >= 1 && level <= 22,
          "invalid worker count or zstd level");
    J plan;
    try {
      plan = readJson(argv[2]);
    } catch (const std::exception &e) {
      // A single-job invocation knows the worker ID even if the plan is
      // unreadable. Later failures are reported by the shared builder.
      fs::create_directories(argv[6]);
      save(File(argv[6]) / ("worker-"s + argv[3] + ".failure.txt"),
           string(e.what()));
      throw;
    }
    build(plan, argv[3], argv[4], argv[5], argv[6], count, level);
  } else if (cmd == "windows" && argc >= 4) {
    vector<string> regions;
    bool bathy = false;
    for (int i = 4; i < argc; i++)
      if (string(argv[i]) == "--bathymetry")
        bathy = true;
      else
        regions.emplace_back(argv[i]);
    windows(argv[2], argv[3], regions, 15, bathy);
  } else if (cmd == "classify") {
    string line;
    while (std::getline(std::cin, line)) {
      auto roles = classify(J::parse(line));
      J out = J::array();
      for (auto &r : roles)
        out.push_back(r.kind);
      std::cout << out.dump() << "\n";
    }
  } else {
    Names a(argv + 1, argv + argc);
    if (cmd == "seeds" && argc >= 3)
      seeds(a);
    else if (a.empty() || (!planning(a) && !publish(a) && !inspect(a)))
      throw std::runtime_error(
          "usage: osea-translate route PLAN SOURCE PBF OUT | build PLAN JOB "
          "CACHE ROUTED OUT [WORKERS] [LEVEL] | windows CACHE OUT [REGIONS...] "
          "[--bathymetry] | plan | regions | remaining REGIONS CATALOG | ready | group | pack | assemble | batch | "
          "audit | validate | preview | measure | bindings | discover PBF EVIDENCE");
  }
  return 0;
} catch (const std::exception &e) {
  std::cerr << "osea-translate: " << e.what() << "\n";
  return 1;
}
