#pragma once

#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <lattice-tools/Document.hpp>
#include <lattice-tools/Param.hpp>

namespace Lattice {

/// Declared as a child node that owns a single-selection file choice
/// (`selected`, `path`).
class FileVariants {
public:
  using Receiver = std::function<ParamResult(const std::filesystem::path &)>;
  struct Editing {
    std::function<Document()> capture;
    std::function<int64_t()> changes;
  };

  FileVariants(std::vector<std::string> extensions, Receiver receive,
               Editing editing = {})
      : extensions(std::move(extensions)), receive_(std::move(receive)),
        editing_(std::move(editing)) {}

  std::vector<std::string> extensions; ///< File extensions including the dot.

  void setSources(std::map<std::string, std::filesystem::path> sources) {
    sources_ = std::move(sources);
  }
  const std::map<std::string, std::filesystem::path> &sources() const noexcept {
    return sources_;
  }
  std::vector<std::string> options() const {
    std::vector<std::string> result;
    result.reserve(sources_.size());
    for (const auto &[name, _] : sources_)
      result.push_back(name);
    return result;
  }

  void setDefault(std::string name) { chosen_ = std::move(name); }
  void setDeferred(bool deferred) noexcept { deferred_ = deferred; }

  /// Select by variant name and deliver its file to the receiver unless
  /// deferred.
  ParamResult choose(const std::string &name, bool reload = false) {
    const auto it = sources_.find(name);
    if (it == sources_.end())
      return reject(ParamError::Choice, std::format("no variant '{}'", name), 0,
                    0, options());
    if (deferred_) {
      chosen_ = name;
      return {};
    }
    if (!reload && chosen_ == name && selected_ == it->second)
      return {};
    if (auto result = receive_(it->second); !result)
      return result;
    chosen_ = name;
    selected_ = it->second;
    for (const auto &cb : onChanged_)
      cb();
    return {};
  }

  /// Deliver the path directly and publish it only after the receiver accepts
  /// it.
  ParamResult select(const std::filesystem::path &file) {
    if (auto result = receive_(file); !result)
      return result;
    selected_ = file;
    for (const auto &cb : onChanged_)
      cb();
    return {};
  }

  const std::string &chosen() const noexcept { return chosen_; }
  const std::filesystem::path &selected() const noexcept { return selected_; }
  std::string selectedPath() const {
    if (selected_.empty())
      return {};
    const auto utf8 = selected_.generic_u8string();
    return std::string(utf8.begin(), utf8.end());
  }

  bool editable() const noexcept { return bool(editing_.capture); }
  int64_t changes() const { return editing_.changes ? editing_.changes() : 0; }
  Document capture() const { return editing_.capture(); }

  void onChanged(std::function<void()> callback) {
    if (callback)
      onChanged_.push_back(std::move(callback));
  }

private:
  Receiver receive_;
  Editing editing_;
  std::map<std::string, std::filesystem::path> sources_;
  std::string chosen_;
  std::filesystem::path selected_;
  bool deferred_ = false;
  std::vector<std::function<void()>> onChanged_;
};

} // namespace Lattice
