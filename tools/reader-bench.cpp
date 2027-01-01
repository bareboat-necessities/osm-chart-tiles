// Copyright (c) 2026 Mikhail Grushinskiy
// Standalone Linux/glibc probe. Link the same source against each pinned
// reader. Time and C++ memory accounting exclude catalog parsing and visits.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <malloc.h>
#include <new>
#include <osea/reader.hpp>
namespace {
std::size_t live{}, requested{}, allocated{}, peak{}, calls{};
struct alignas(std::max_align_t) Header {
  std::size_t bytes;
};
} // namespace
void *operator new(std::size_t n) {
  if (n > SIZE_MAX - sizeof(Header))
    throw std::bad_alloc();
  auto *p = static_cast<Header *>(std::malloc(sizeof(Header) + n));
  if (!p)
    throw std::bad_alloc();
  p->bytes = n;
  ++calls;
  ++live;
  requested += n;
  peak = std::max(peak, requested);
  allocated += malloc_usable_size(p) - sizeof(Header);
  return p + 1;
}
void operator delete(void *ptr) noexcept {
  if (!ptr)
    return;
  auto *p = static_cast<Header *>(ptr) - 1;
  allocated -= malloc_usable_size(p) - sizeof(Header);
  requested -= p->bytes;
  --live;
  std::free(p);
}
void operator delete(void *p, std::size_t) noexcept { ::operator delete(p); }

int main(int argc, char **argv) {
  using namespace osea;
  if (argc < 2)
    return 2;
  std::vector<Tile> tiles;
  for (int i = 1; i < argc; ++i) {
    auto file = std::filesystem::path(argv[i]);
    if (file.extension() == ".osea") {
      auto tile = tileIdentity(file.filename());
      tile.file = file;
      tiles.push_back(std::move(tile));
    } else {
      auto c = Catalog::open(file);
      tiles.insert(tiles.end(), c.tiles.begin(), c.tiles.end());
    }
  }
  for (bool partial : {false, true}) {
    Stats total;
    auto start = std::chrono::steady_clock::now();
    size_t before = calls, baseline = requested;
    peak = requested;
    for (const auto &t : tiles) {
      Query q;
      if (partial) {
        q.scale = bands.at(t.band - 1).scale;
        q.surfaces = false;
        q.bounds = t.bounds;
        q.bounds[2] = (t.bounds[0] + t.bounds[2]) / 2;
        q.bounds[3] = (t.bounds[1] + t.bounds[3]) / 2;
      }
      auto s = read(t, q, [](Feature &&) {});
      total.blocks += s.blocks;
      total.features += s.features;
      total.decoded += s.decoded;
      total.compressed += s.compressed;
    }
    auto ms = std::chrono::duration<double, std::milli>(
                  std::chrono::steady_clock::now() - start)
                  .count();
    auto count = calls - before, high = peak - baseline;
    std::cout << (partial ? "partial" : "full") << " " << total.blocks << " "
              << total.features << " " << total.decoded << " "
              << total.compressed << " " << count << " " << high << " " << ms
              << '\n';
  }
}
