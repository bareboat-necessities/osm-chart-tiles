// Copyright (c) 2026 Mikhail Grushinskiy
#include "shore_index.hpp"
#include <mutex>
#include <numeric>
#include <sqlite3.h>

namespace chart {
namespace {
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
Statement prepare(sqlite3 *db, const char *sql) {
  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK)
    throw std::runtime_error(sqlite3_errmsg(db));
  return {stmt, sqlite3_finalize};
}
void bind(sqlite3_stmt *stmt, Box box) {
  for (int i = 0; i < 4; ++i)
    check(sqlite3_bind_double(stmt, i + 1, box[i]) == SQLITE_OK,
          "cannot bind shoreline bounds");
}
constexpr size_t page = 64;
} // namespace

struct ShoreIndex::Data {
  vector<Entry> entries;
  vector<size_t> order;
  std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db{nullptr, sqlite3_close};
  Statement find{nullptr, sqlite3_finalize};
  mutable std::mutex mutex;

  explicit Data(vector<Entry> input) : entries(std::move(input)), order(entries.size()) {
    check(!entries.empty(), "missing shape index");
    sqlite3 *handle = nullptr;
    int rc = sqlite3_open(":memory:", &handle);
    db.reset(handle);
    check(rc == SQLITE_OK, "cannot open shoreline index");
    auto exec = [&](const char *sql) {
      if (sqlite3_exec(handle, sql, nullptr, nullptr, nullptr) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(handle));
    };
    exec("CREATE VIRTUAL TABLE shore USING rtree(id,west,east,south,north); BEGIN");
    auto insert = prepare(handle, "INSERT INTO shore VALUES(?5,?1,?3,?2,?4)");
    // Sort-tile-recursive packing keeps the SQL index small even for the
    // 800,562 records in the Full sheet. Sort an indirection by latitude
    // within each longitude strip, preserving the original ordinal.
    std::sort(entries.begin(), entries.end(),
              [](auto &a, auto &b) { return a.b[0] < b.b[0]; });
    std::iota(order.begin(), order.end(), 0);
    const size_t strip = page * size_t(std::ceil(std::sqrt(double(order.size()) / page)));
    for (size_t i = 0; i < order.size(); i += strip) {
      auto end = std::min(i + strip, order.size());
      std::sort(order.begin() + i, order.begin() + end,
                [&](auto a, auto b) { return entries[a].b[1] < entries[b].b[1]; });
    }
    for (size_t i = 0; i < order.size(); i += page) {
      auto box = entries[order[i]].b;
      for (size_t j = i + 1; j < std::min(i + page, order.size()); ++j)
        expand(box, entries[order[j]].b);
      bind(insert.get(), box);
      if (sqlite3_bind_int64(insert.get(), 5, i) != SQLITE_OK ||
          sqlite3_step(insert.get()) != SQLITE_DONE ||
          sqlite3_reset(insert.get()) != SQLITE_OK)
        throw std::runtime_error(sqlite3_errmsg(handle));
    }
    exec("COMMIT");
    find = prepare(handle, "SELECT id FROM shore WHERE west<=?3 AND east>=?1 "
                           "AND south<=?4 AND north>=?2");
  }
};

ShoreIndex::ShoreIndex(vector<Entry> entries)
    : data(std::make_shared<Data>(std::move(entries))) {}

vector<int> ShoreIndex::query(Box window, double tolerance) const {
  vector<size_t> pages;
  {
    // Share one read-only index. No lock is held during geometry work.
    std::lock_guard lock(data->mutex);
    auto *stmt = data->find.get();
    bind(stmt, window);
    int status;
    while ((status = sqlite3_step(stmt)) == SQLITE_ROW)
      pages.push_back(sqlite3_column_int64(stmt, 0));
    if (sqlite3_reset(stmt) != SQLITE_OK || status != SQLITE_DONE)
      throw std::runtime_error(sqlite3_errmsg(data->db.get()));
  }
  vector<size_t> hits;
  for (const auto i : pages) {
    for (size_t j = i; j < std::min(i + page, data->order.size()); ++j) {
      auto ordinal = data->order[j];
      const auto &b = data->entries[ordinal].b;
      if (touches(b, window) && std::max(b[2]-b[0], b[3]-b[1]) >= tolerance)
        hits.push_back(ordinal);
    }
  }
  std::sort(hits.begin(), hits.end());
  vector<int> result;
  result.reserve(hits.size());
  for (auto i : hits) result.push_back(data->entries[i].id);
  return result;
}
} // namespace chart
