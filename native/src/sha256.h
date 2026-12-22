#ifndef FUCKSHELL51_SHA256_H_
#define FUCKSHELL51_SHA256_H_

#include <string>

namespace fs51 {

// Returns the lowercase hex SHA-256 of a file, or an empty string on I/O error.
std::string sha256FileHex(const std::string& path);

}  // namespace fs51

#endif  // FUCKSHELL51_SHA256_H_