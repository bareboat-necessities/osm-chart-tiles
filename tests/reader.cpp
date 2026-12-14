#include <future>
#include <iostream>
#include <osea/reader.hpp>
using namespace osea;
void check(bool b) {
  if (!b)
    throw std::runtime_error("test assertion failed");
}
template <class Fn> void rejects(Fn fn) {
  try {
    fn();
  } catch (const std::exception &) {
    return;
  }
  check(false);
}
int main(int argc, char **argv) try {
  check(argc == 2);
  Tile t{argv[1]};
  auto visit = [](Feature &&) {};
  auto one = [&]() { return read(t, Query{}, visit).features; };
  auto other = std::async(std::launch::async, one);
  check(one() == other.get());
  verify(t);
  std::stop_source cancel;
  cancel.request_stop();
  rejects([&]() { read(t, Query{}, visit, {}, cancel.get_token()); });
  Limits limits;
  limits.blockBytes = 10;
  rejects([&]() { read(t, Query{}, visit, limits); });
  limits = {};
  limits.totalBytes = 1;
  rejects([&]() { read(t, Query{}, visit, limits); });
  limits = {};
  limits.maxBlocks = 1;
  rejects([&]() { read(t, Query{}, visit, limits); });
  limits = {};
  limits.windowLog = 1;
  rejects([&]() { read(t, Query{}, visit, limits); });
  Query q;
  q.features = false;
  check(read(t, q, visit).blocks == 1);
  q.level = 5;
  rejects([&]() { read(t, q, visit); });
  return 0;
} catch (std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
