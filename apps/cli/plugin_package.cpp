/**
 * @file plugin_package.cpp
 * @brief Minimal .srpkg reader: zip entries, checksum and minisign verification.
 */
#include "plugin_package.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include <fstream>
#include <nlohmann/json.hpp>

#if defined(SRSP_HAVE_PLUGIN_PACKAGE)
#include <openssl/evp.h>
#include <zlib.h>
#endif

namespace srsp::cli {

bool plugin_package_supported() noexcept {
#if defined(SRSP_HAVE_PLUGIN_PACKAGE)
  return true;
#else
  return false;
#endif
}

#if defined(SRSP_HAVE_PLUGIN_PACKAGE)
namespace {

std::uint16_t read_u16(const std::string& data, std::size_t offset) {
  return static_cast<std::uint16_t>(static_cast<unsigned char>(data[offset]) |
                                    (static_cast<unsigned char>(data[offset + 1]) << 8));
}

std::uint32_t read_u32(const std::string& data, std::size_t offset) {
  return static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset])) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 1])) << 8) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 2])) << 16) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 3])) << 24);
}

std::string to_hex(const unsigned char* bytes, std::size_t size) {
  static const char digits[] = "0123456789abcdef";
  std::string text;
  text.reserve(size * 2);
  for (std::size_t i = 0; i < size; ++i) {
    text.push_back(digits[bytes[i] >> 4]);
    text.push_back(digits[bytes[i] & 0x0f]);
  }
  return text;
}

bool sha256_hex(const std::string& data, std::string* hex, std::string* error) {
  unsigned char digest[EVP_MAX_MD_SIZE];
  unsigned int length = 0;
  EVP_MD_CTX* context = EVP_MD_CTX_new();
  if (context == nullptr) {
    *error = "cannot allocate digest context";
    return false;
  }
  const bool ok = EVP_DigestInit_ex(context, EVP_sha256(), nullptr) == 1 &&
                  EVP_DigestUpdate(context, data.data(), data.size()) == 1 &&
                  EVP_DigestFinal_ex(context, digest, &length) == 1;
  EVP_MD_CTX_free(context);
  if (!ok) {
    *error = "SHA-256 failed";
    return false;
  }
  *hex = to_hex(digest, length);
  return true;
}

std::vector<unsigned char> base64_decode(const std::string& text) {
  std::vector<unsigned char> out;
  int value = 0;
  int bits = 0;
  for (char c : text) {
    int digit = -1;
    if (c >= 'A' && c <= 'Z') {
      digit = c - 'A';
    } else if (c >= 'a' && c <= 'z') {
      digit = c - 'a' + 26;
    } else if (c >= '0' && c <= '9') {
      digit = c - '0' + 52;
    } else if (c == '+') {
      digit = 62;
    } else if (c == '/') {
      digit = 63;
    } else if (c == '=') {
      break;
    } else {
      continue;
    }
    value = (value << 6) | digit;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<unsigned char>((value >> bits) & 0xff));
    }
  }
  return out;
}

bool ed25519_verify(const std::string& public_key, const std::string& signature,
                    const std::string& message) {
  if (public_key.size() != 32 || signature.size() != 64) {
    return false;
  }
  EVP_PKEY* key = EVP_PKEY_new_raw_public_key(
      EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char*>(public_key.data()),
      public_key.size());
  if (key == nullptr) {
    return false;
  }
  EVP_MD_CTX* context = EVP_MD_CTX_new();
  if (context == nullptr) {
    EVP_PKEY_free(key);
    return false;
  }
  const bool ok =
      EVP_DigestVerifyInit(context, nullptr, nullptr, nullptr, key) == 1 &&
      EVP_DigestVerify(context, reinterpret_cast<const unsigned char*>(signature.data()),
                       signature.size(), reinterpret_cast<const unsigned char*>(message.data()),
                       message.size()) == 1;
  EVP_MD_CTX_free(context);
  EVP_PKEY_free(key);
  return ok;
}

struct Entry {
  std::string name;
  std::string bytes;
};

bool read_file(const std::string& path, std::string* out) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    return false;
  }
  out->assign((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  return true;
}

bool read_zip(const std::string& path, std::vector<Entry>* entries, std::string* error) {
  std::string data;
  if (!read_file(path, &data)) {
    *error = "cannot read package: " + path;
    return false;
  }
  if (data.size() < 22) {
    *error = "package is too small";
    return false;
  }
  std::size_t eocd = std::string::npos;
  const std::size_t lowest = data.size() > 65557 ? data.size() - 65557 : 0;
  for (std::size_t i = data.size() - 22;; --i) {
    if (read_u32(data, i) == 0x06054b50u) {
      eocd = i;
      break;
    }
    if (i == lowest) {
      break;
    }
  }
  if (eocd == std::string::npos) {
    *error = "zip end-of-central-directory record is missing";
    return false;
  }
  const std::uint16_t count = read_u16(data, eocd + 10);
  const std::uint32_t directory_offset = read_u32(data, eocd + 16);
  if (count > 4096 || directory_offset >= data.size()) {
    *error = "zip central directory is out of bounds";
    return false;
  }
  std::size_t cursor = directory_offset;
  for (std::uint16_t index = 0; index < count; ++index) {
    if (cursor + 46 > data.size() || read_u32(data, cursor) != 0x02014b50u) {
      *error = "zip central directory entry is invalid";
      return false;
    }
    const std::uint16_t method = read_u16(data, cursor + 10);
    const std::uint32_t compressed = read_u32(data, cursor + 20);
    const std::uint32_t uncompressed = read_u32(data, cursor + 24);
    const std::uint16_t name_length = read_u16(data, cursor + 28);
    const std::uint16_t extra_length = read_u16(data, cursor + 30);
    const std::uint16_t comment_length = read_u16(data, cursor + 32);
    const std::uint32_t local_offset = read_u32(data, cursor + 42);
    if (cursor + 46 + name_length > data.size()) {
      *error = "zip entry name is out of bounds";
      return false;
    }
    std::string name = data.substr(cursor + 46, name_length);
    // Compress-Archive on Windows writes backslash separators; normalise them.
    std::replace(name.begin(), name.end(), '\\', '/');
    cursor += 46 + name_length + extra_length + comment_length;
    if (!name.empty() && name.back() == '/') {
      continue;
    }
    if (name.find("..") != std::string::npos || name.find(':') != std::string::npos ||
        (!name.empty() && name.front() == '/')) {
      *error = "zip entry has an unsafe path: " + name;
      return false;
    }
    if (uncompressed > 64u * 1024u * 1024u || compressed > 64u * 1024u * 1024u) {
      *error = "zip entry is too large: " + name;
      return false;
    }
    if (local_offset + 30 > data.size() || read_u32(data, local_offset) != 0x04034b50u) {
      *error = "zip local header is invalid for " + name;
      return false;
    }
    const std::uint16_t local_name = read_u16(data, local_offset + 26);
    const std::uint16_t local_extra = read_u16(data, local_offset + 28);
    const std::size_t data_offset =
        static_cast<std::size_t>(local_offset) + 30 + local_name + local_extra;
    if (data_offset + compressed > data.size()) {
      *error = "zip entry data is out of bounds: " + name;
      return false;
    }
    Entry entry;
    entry.name = name;
    if (method == 0) {
      entry.bytes = data.substr(data_offset, compressed);
    } else if (method == 8) {
      entry.bytes.resize(uncompressed);
      z_stream stream{};
      if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
        *error = "zlib initialisation failed";
        return false;
      }
      stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data() + data_offset));
      stream.avail_in = compressed;
      stream.next_out = reinterpret_cast<Bytef*>(entry.bytes.data());
      stream.avail_out = uncompressed;
      int result = inflate(&stream, Z_FINISH);
      inflateEnd(&stream);
      if (result != Z_STREAM_END && !(uncompressed == 0 && result == Z_BUF_ERROR)) {
        *error = "zip entry could not be inflated: " + name;
        return false;
      }
    } else {
      *error = "unsupported zip compression method for " + name;
      return false;
    }
    entries->push_back(std::move(entry));
  }
  return true;
}

std::vector<std::string> split_lines(const std::string& text) {
  std::vector<std::string> lines;
  std::size_t start = 0;
  while (start <= text.size()) {
    const std::size_t end = text.find('\n', start);
    std::string line =
        text.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    lines.push_back(line);
    if (end == std::string::npos) {
      break;
    }
    start = end + 1;
  }
  return lines;
}

bool verify_signature(const std::vector<Entry>& entries, const std::string& checksums,
                      const std::string& public_key_path, std::string* error) {
  std::string signature_text;
  for (const auto& entry : entries) {
    if (entry.name == "META-INF/signature.minisig") {
      signature_text = entry.bytes;
    }
  }
  std::string public_text;
  if (!read_file(public_key_path, &public_text)) {
    *error = "cannot read public key: " + public_key_path;
    return false;
  }
  const auto public_lines = split_lines(public_text);
  if (public_lines.size() < 2) {
    *error = "public key file is malformed";
    return false;
  }
  const auto public_bytes = base64_decode(public_lines[1]);
  if (public_bytes.size() != 42 || public_bytes[0] != 'E' || public_bytes[1] != 'd') {
    *error = "public key is not minisign Ed25519";
    return false;
  }
  const auto signature_lines = split_lines(signature_text);
  if (signature_lines.size() < 4) {
    *error = "signature.minisig is malformed";
    return false;
  }
  const auto signature_bytes = base64_decode(signature_lines[1]);
  if (signature_bytes.size() != 74 || signature_bytes[0] != 'E' || signature_bytes[1] != 'd') {
    *error = "signature is not minisign Ed25519";
    return false;
  }
  for (int i = 0; i < 8; ++i) {
    if (public_bytes[2 + i] != signature_bytes[2 + i]) {
      *error = "signature key id does not match the public key";
      return false;
    }
  }
  const std::string public_raw(public_bytes.begin() + 10, public_bytes.begin() + 42);
  const std::string signature_raw(signature_bytes.begin() + 10, signature_bytes.begin() + 74);
  if (!ed25519_verify(public_raw, signature_raw, checksums)) {
    *error = "signature verification failed";
    return false;
  }
  const std::string comment_line = signature_lines[2];
  const std::string prefix = "trusted comment: ";
  if (comment_line.rfind(prefix, 0) != 0) {
    *error = "trusted comment is malformed";
    return false;
  }
  const std::string trusted = comment_line.substr(prefix.size());
  const auto global_bytes = base64_decode(signature_lines[3]);
  if (global_bytes.size() != 64) {
    *error = "trusted signature is malformed";
    return false;
  }
  const std::string global(global_bytes.begin(), global_bytes.end());
  if (!ed25519_verify(public_raw, global, signature_raw + trusted)) {
    *error = "trusted comment signature verification failed";
    return false;
  }
  return true;
}

}  // namespace

bool install_plugin_package(const std::string& package_path, const std::string& install_root,
                            bool allow_unsigned, const std::string& public_key_path,
                            InstalledPlugin* installed, std::string* error) {
  std::vector<Entry> entries;
  if (!read_zip(package_path, &entries, error)) {
    return false;
  }
  const std::string* manifest_text = nullptr;
  const std::string* checksums_text = nullptr;
  bool has_signature = false;
  for (const auto& entry : entries) {
    if (entry.name == "plugin.json") {
      manifest_text = &entry.bytes;
    } else if (entry.name == "META-INF/checksums.json") {
      checksums_text = &entry.bytes;
    } else if (entry.name == "META-INF/signature.minisig") {
      has_signature = true;
    }
  }
  if (manifest_text == nullptr) {
    *error = "plugin.json is missing in the package";
    return false;
  }
  if (checksums_text == nullptr) {
    *error = "META-INF/checksums.json is missing";
    return false;
  }
  const nlohmann::json manifest = nlohmann::json::parse(*manifest_text, nullptr, false);
  if (manifest.is_discarded() || !manifest.is_object() || !manifest.contains("id") ||
      !manifest.contains("version")) {
    *error = "plugin.json needs id and version";
    return false;
  }
  const std::string id = manifest.value("id", "");
  const std::string version = manifest.value("version", "");
  if (id.empty() || version.empty()) {
    *error = "plugin.json needs id and version";
    return false;
  }

  if (!has_signature) {
    if (!allow_unsigned) {
      *error = "package is unsigned; pass --allow-unsigned to accept it";
      return false;
    }
  } else {
    if (public_key_path.empty()) {
      *error = "signed package needs --public-key <minisign.pub>";
      return false;
    }
    if (!verify_signature(entries, *checksums_text, public_key_path, error)) {
      return false;
    }
  }

  const nlohmann::json checksums = nlohmann::json::parse(*checksums_text, nullptr, false);
  if (checksums.is_discarded() || !checksums.is_object() || !checksums.contains("files")) {
    *error = "META-INF/checksums.json is invalid";
    return false;
  }
  std::map<std::string, std::string> expected;
  for (const auto& item : checksums["files"]) {
    expected[item.value("path", "")] = item.value("sha256", "");
  }
  std::map<std::string, std::string> actual;
  for (const auto& entry : entries) {
    if (entry.name == "META-INF/checksums.json" || entry.name == "META-INF/signature.minisig") {
      continue;
    }
    std::string digest;
    if (!sha256_hex(entry.bytes, &digest, error)) {
      return false;
    }
    actual[entry.name] = digest;
  }
  for (const auto& [name, digest] : expected) {
    const auto it = actual.find(name);
    if (it == actual.end()) {
      *error = "checksums lists a missing file: " + name;
      return false;
    }
    if (it->second != digest) {
      *error = "checksum mismatch: " + name;
      return false;
    }
  }
  for (const auto& [name, digest] : actual) {
    (void)digest;
    if (expected.find(name) == expected.end()) {
      *error = "package contains an unlisted file: " + name;
      return false;
    }
  }

  namespace fs = std::filesystem;
  const fs::path root(install_root);
  const fs::path target = root / id / version;
  std::error_code ec;
  fs::remove_all(target, ec);
  fs::create_directories(target, ec);
  if (ec) {
    *error = "cannot create install directory: " + target.string();
    return false;
  }
  for (const auto& entry : entries) {
    const fs::path path = target / fs::path(entry.name);
    fs::create_directories(path.parent_path(), ec);
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(entry.bytes.data(), static_cast<std::streamsize>(entry.bytes.size()));
    if (!output) {
      *error = "cannot write " + path.string();
      return false;
    }
  }

  const fs::path state_path = root / "installed.json";
  nlohmann::json state = nlohmann::json::object();
  std::string previous;
  {
    std::string existing;
    if (read_file(state_path.string(), &existing)) {
      nlohmann::json parsed = nlohmann::json::parse(existing, nullptr, false);
      if (!parsed.is_discarded() && parsed.is_object()) {
        state = parsed;
        if (state.contains(id)) {
          const auto& item = state[id];
          if (item.is_string()) {
            previous = item.get<std::string>();
          } else if (item.is_object()) {
            previous = item.value("active", "");
          }
        }
      }
    }
  }
  if (previous == version) {
    previous.clear();
  }
  state[id] = nlohmann::json{{"active", version}, {"previous", previous}};
  {
    std::ofstream output(state_path, std::ios::binary | std::ios::trunc);
    output << state.dump(2);
    if (!output) {
      *error = "cannot write installed.json";
      return false;
    }
  }
  fs::directory_iterator iterator(root / id, ec);
  for (; !ec && iterator != fs::directory_iterator(); iterator.increment(ec)) {
    if (iterator->is_directory(ec) && iterator->path().filename().string() != version &&
        iterator->path().filename().string() != previous) {
      fs::remove_all(iterator->path(), ec);
    }
  }
  if (installed != nullptr) {
    installed->id = id;
    installed->version = version;
    installed->directory = target.string();
  }
  return true;
}

#else

bool install_plugin_package(const std::string&, const std::string&, bool, const std::string&,
                            InstalledPlugin*, std::string* error) {
  if (error != nullptr) {
    *error = "this build has no zlib/OpenSSL plugin package support";
  }
  return false;
}

#endif

}  // namespace srsp::cli
