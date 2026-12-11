#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <lattice-tools/Value.hpp>

namespace Lattice {

class Document {
public:
  Document() = default;

  explicit Document(Object root) : root_(std::move(root)) {}

  const Value *get(std::string_view key) const {
    auto it = root_.find(std::string(key));
    if (it == root_.end())
      return nullptr;
    return &it->second;
  }

  Value *get(std::string_view key) {
    auto it = root_.find(std::string(key));
    if (it == root_.end())
      return nullptr;
    return &it->second;
  }

  const Value *section(std::string_view name) const { return get(name); }

  const Object &root() const noexcept { return root_; }

  Object &root() noexcept { return root_; }

  /// Where a key was written, by its dotted path ("ClassicMD.space.shape"):
  /// "line:column". Filled by parsers that know positions; empty for
  /// documents built in code.
  std::unordered_map<std::string, std::string> locations;

  std::string location(const std::string &path) const {
    const auto found = locations.find(path);
    return found == locations.end() ? std::string{} : found->second;
  }

private:
  Object root_;
};

class DocumentIO {
public:
  virtual ~DocumentIO() = default;
  virtual Document read(const std::filesystem::path &path) const = 0;
  virtual void write(const std::filesystem::path &path,
                     const Document &document) const = 0;
  virtual bool supports(const std::filesystem::path &path) const = 0;
};

} // namespace Lattice
