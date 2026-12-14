#pragma once

#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <lattice-tools/Param.hpp>
#include <lattice-tools/Value.hpp>

namespace Lattice {

/// Multi-select file collection exported as per-file bool toggles and read-only
/// `paths`.
class FileSet {
public:
  using Receiver =
      std::function<ParamResult(const std::filesystem::path &, bool enabled)>;
  struct Entry {
    std::filesystem::path file;
    bool enabled = false;
  };

  explicit FileSet(std::vector<std::string> extensions, Receiver receive = {},
                   bool autoIndex = true)
      : extensions(std::move(extensions)), autoIndex(autoIndex),
        receive_(std::move(receive)) {}

  std::vector<std::string> extensions; ///< File extensions including the dot.
  bool autoIndex = true; ///< Populated from config folders by Serializer.

  /// Update available files while preserving enabled flags of entries that
  /// stay.
  void setSources(std::map<std::string, std::filesystem::path> sources) {
    const auto before = selected();
    std::vector<std::filesystem::path> removedEnabled;
    std::vector<std::filesystem::path> updatedEnabled;
    for (auto it = entries_.begin(); it != entries_.end();) {
      if (!sources.contains(it->first)) {
        if (it->second.enabled)
          removedEnabled.push_back(it->second.file);
        it = entries_.erase(it);
      } else {
        ++it;
      }
    }
    for (auto &[name, path] : sources) {
      if (const auto it = entries_.find(name); it != entries_.end()) {
        if (it->second.file != path) {
          it->second.file = std::move(path);
          if (it->second.enabled)
            updatedEnabled.push_back(it->second.file);
        }
      } else {
        entries_.emplace(name, Entry{std::move(path), false});
      }
    }
    for (const auto &cb : onSourcesChanged_)
      cb();
    if (receive_) {
      for (const auto &file : removedEnabled)
        (void)receive_(file, false);
      for (const auto &file : updatedEnabled)
        (void)receive_(file, true);
    }
    if (selected() != before)
      for (const auto &cb : onChanged_)
        cb();
  }

  const std::map<std::string, Entry> &entries() const noexcept {
    return entries_;
  }
  std::map<std::string, Entry> &entries() noexcept { return entries_; }

  bool isEnabled(const std::string &name) const noexcept {
    const auto it = entries_.find(name);
    return it != entries_.end() && it->second.enabled;
  }

  ParamResult setEnabled(const std::string &name, bool enabled) {
    const auto it = entries_.find(name);
    if (it == entries_.end())
      return reject(ParamError::Invalid, std::format("no file '{}'", name));
    if (it->second.enabled == enabled)
      return {};
    const std::filesystem::path file = it->second.file;
    if (receive_) {
      const std::string prevToggling = std::exchange(toggling_, name);
      ParamResult result;
      try {
        result = receive_(file, enabled);
      } catch (...) {
        toggling_ = prevToggling;
        throw;
      }
      toggling_ = prevToggling;
      if (!result)
        return result;
    }
    const auto after = entries_.find(name);
    if (after != entries_.end() && after->second.enabled != enabled) {
      after->second.enabled = enabled;
      for (const auto &cb : onChanged_)
        cb();
    }
    return {};
  }

  /// Reflect an external state change without invoking `receive_`.
  void syncEnabled(const std::string &name, bool enabled) {
    const auto it = entries_.find(name);
    if (it == entries_.end() || it->second.enabled == enabled)
      return;
    it->second.enabled = enabled;
    if (name != toggling_) {
      for (const auto &cb : onEntrySynced_)
        cb(name);
    }
    for (const auto &cb : onChanged_)
      cb();
  }

  std::vector<std::filesystem::path> selected() const {
    std::vector<std::filesystem::path> result;
    for (const auto &[_, entry] : entries_)
      if (entry.enabled)
        result.push_back(entry.file);
    return result;
  }

  Array selectedPaths() const {
    Array result;
    for (const auto &[_, entry] : entries_) {
      if (!entry.enabled)
        continue;
      const auto utf8 = entry.file.generic_u8string();
      result.emplace_back(std::string(utf8.begin(), utf8.end()));
    }
    return result;
  }

  void onChanged(std::function<void()> callback) {
    if (callback)
      onChanged_.push_back(std::move(callback));
  }
  void onSourcesChanged(std::function<void()> callback) {
    if (callback)
      onSourcesChanged_.push_back(std::move(callback));
  }
  void onEntrySynced(std::function<void(const std::string &)> callback) {
    if (callback)
      onEntrySynced_.push_back(std::move(callback));
  }

private:
  Receiver receive_;
  std::map<std::string, Entry> entries_;
  std::string toggling_;
  std::vector<std::function<void()>> onChanged_;
  std::vector<std::function<void()>> onSourcesChanged_;
  std::vector<std::function<void(const std::string &)>> onEntrySynced_;
};

} // namespace Lattice
