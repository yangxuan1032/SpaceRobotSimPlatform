/**
 * @file plugin_package.hpp
 * @brief Minimal .srpkg reader: zip entries, checksum and minisign verification.
 *
 * Kept separate from main.cpp so the CLI's plugin install path can verify the
 * package without the PowerShell scripts. Uses zlib for deflate and OpenSSL for
 * SHA-256 and Ed25519.
 */
#ifndef SRSP_CLI_PLUGIN_PACKAGE_HPP
#define SRSP_CLI_PLUGIN_PACKAGE_HPP

#include <string>

namespace srsp::cli {

/** @brief Result of a successful plugin install. */
struct InstalledPlugin {
  std::string id;
  std::string version;
  std::string directory;
};

/**
 * @brief Verifies and installs an .srpkg package.
 * @param package_path .srpkg file.
 * @param install_root Destination root (holds <id>/<version>/ and installed.json).
 * @param allow_unsigned Accept a package without META-INF/signature.minisig.
 * @param public_key_path Minisign public key file, required for signed packages.
 * @param error Receives a description when the function fails.
 * @return True when verified and installed.
 */
bool install_plugin_package(const std::string& package_path, const std::string& install_root,
                            bool allow_unsigned, const std::string& public_key_path,
                            InstalledPlugin* installed, std::string* error);

/** @brief True when the package was built with zlib and OpenSSL available. */
bool plugin_package_supported() noexcept;

}  // namespace srsp::cli

#endif  // SRSP_CLI_PLUGIN_PACKAGE_HPP
