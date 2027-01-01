// Copyright (c) 2026 Mikhail Grushinskiy
#include "shore_index.hpp"
#include <future>
#include <random>

using namespace chart;

int main() {
  using Entry = ShoreIndex::Entry;
  vector<Entry> entries{
      {{-4, -1, -1, 1}, 0}, {{-1, 1, 2, 4}, 1}, {{2, 2, 2, 2}, 2},
      {{-1.00000001, .2, -.99999999, .3}, 3}, {{-180, -90, 180, 90}, 4}};
  std::mt19937 random(831);
  std::uniform_real_distribution<double> position(-5, 5), length(0, .5);
  for (int i = 5; i < 4103; ++i) {
    auto x = position(random), y = position(random);
    entries.push_back({{x, y, x + length(random), y + length(random)}, i});
  }
  ShoreIndex index(entries);
  std::sort(entries.begin(), entries.end(),
            [](auto &a, auto &b) { return a.b[0] < b.b[0]; });
  auto compare = [&](Box window, double limit) {
    vector<int> hits;
    for (auto &[b, id] : entries)
      if (touches(b, window) && std::max(b[2] - b[0], b[3] - b[1]) >= limit)
        hits.push_back(id);
    check(index.query(window, limit) == hits, "shoreline order or extent");
  };
  compare({-180, -90, 180, 90}, 0);
  compare({-1, 1, 2, 2}, 0);
  compare({-.99999998, .2, -.99, .3}, 0);
  compare({-1.00000001, .2, -1, .3}, .1);
  vector<std::future<void>> workers;
  for (int x = -2; x < 2; ++x)
    workers.push_back(std::async(std::launch::async, [&, x] {
      for (int i = -25; i < 25; ++i)
        compare({double(x), i * .2, x + .25, i * .2 + .25}, i % 2 ? 0 : .24);
    }));
  for (auto &job : workers) job.get();
}
