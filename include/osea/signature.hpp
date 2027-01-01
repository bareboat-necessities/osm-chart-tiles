// Copyright (c) 2026 Mikhail Grushinskiy
#pragma once
// Optional. Check who published a catalog. Needs OpenSSL 1.1.1 or newer: link
// OpenSSL::Crypto. Everything else in OSEA works without it.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <openssl/evp.h>
#include <span>
#include <vector>

namespace osea {
using PublicKey = std::array<std::uint8_t, 32>;
// True if one of the trusted Ed25519 keys signed this exact catalog. Every
// chart, depth and index file is covered, because the catalog names their
// digests.
inline bool signedBy(const std::filesystem::path &catalog, std::span<const PublicKey> trusted) {
  std::ifstream in(catalog, std::ios::binary);
  const std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>(in), {});
  static constexpr std::array<std::uint8_t, 16> head{0x5e, 0x2a, 0x4d, 0x18, 104, 0, 0, 0, 'O', 'S', 'E', 'A', 1, 0, 0, 0};
  constexpr std::size_t size = head.size() + 32 + 64;
  if (bytes.size() <= size) return false;
  const auto *tail = bytes.data() + bytes.size() - size;
  if (std::memcmp(tail, head.data(), head.size())) return false;
  const bool known = std::ranges::any_of(trusted, [&](const PublicKey &key) {
    return !std::memcmp(key.data(), tail + head.size(), key.size());
  });
  if (!known) return false;
  const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
      EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, tail + head.size(), 32), EVP_PKEY_free);
  const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  return key && ctx && EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
         EVP_DigestVerify(ctx.get(), tail + head.size() + 32, 64, bytes.data(), bytes.size() - size) == 1;
}
} // namespace osea
