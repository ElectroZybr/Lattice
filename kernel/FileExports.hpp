#pragma once

#include <map>
#include <memory>
#include <string>

#include <Lattice/kernel/NodeViews.hpp>
#include <lattice-tools/FileSet.hpp>
#include <lattice-tools/FileVariants.hpp>

namespace Lattice {

/// Composition helper: export `selected` (with choices) and read-only `path`
/// for FileVariants.
template <class T>
  requires std::same_as<std::remove_cvref_t<T>, FileVariants>
void exportFileVariants(const ObjectBuild<T> &variants) {
  auto object = variants.ref();
  auto &runtime = *detail::RuntimeAccess::of(object);
  ::NodeBuild node{object.id(), runtime};
  node.param(
      "selected", [object] { return object->chosen(); },
      [object, &runtime](const std::string &value) {
        auto suppress =
            ::NodeBuild{object.id(), runtime}.mutations().suppress();
        return object->choose(value);
      },
      [object] { return object->options(); });
  auto pathParam =
      node.param("path", [object] { return object->selectedPath(); });
  object->onChanged([&runtime, pathId = pathParam.id()] {
    detail::notifyDerived(runtime, pathId);
  });
}

/// Composition helper: export `paths` and synchronized per-file bool toggles
/// for FileSet.
template <class T>
  requires std::same_as<std::remove_cvref_t<T>, FileSet>
void exportFileSet(const ObjectBuild<T> &files) {
  auto object = files.ref();
  auto &runtime = *detail::RuntimeAccess::of(object);
  ::NodeBuild node{object.id(), runtime};
  auto pathsParam =
      node.param("paths", [object] { return object->selectedPaths(); });
  object->onChanged([&runtime, pathsId = pathsParam.id()] {
    detail::notifyDerived(runtime, pathsId);
  });

  struct ExportedEntry {
    ExportId id = InvalidExportId;
    bool enabled = false;
  };
  auto exported = std::make_shared<std::map<std::string, ExportedEntry>>();
  auto sync = [object, &runtime, exported]() {
    if (!detail::nodeActive(runtime, object.id(), object.generation()))
      return;
    const auto &entries = object->entries();
    for (auto it = exported->begin(); it != exported->end();) {
      if (!entries.contains(it->first)) {
        detail::dropExport(runtime, it->second.id);
        it = exported->erase(it);
      } else {
        ++it;
      }
    }
    ::NodeBuild owner{object.id(), runtime};
    const auto exports = owner.exports();
    for (const auto &[name, entry] : entries) {
      if (auto it = exported->find(name); it != exported->end()) {
        it->second.enabled = entry.enabled;
        continue;
      }
      if (name == "paths" || exports.find(object.id(), name) != InvalidExportId)
        continue;
      auto [inserted, _] = exported->emplace(
          name, ExportedEntry{InvalidExportId, entry.enabled});
      auto param = owner.param(name, inserted->second.enabled);
      param.setter([object, exported, name](const bool &value) {
        auto result = object->setEnabled(name, value);
        if (result) {
          if (const auto it = exported->find(name); it != exported->end())
            it->second.enabled = object->isEnabled(name);
        }
        return result;
      });
      inserted->second.id = param.id();
    }
  };
  object->onEntrySynced([object, &runtime, exported](const std::string &name) {
    if (!detail::nodeActive(runtime, object.id(), object.generation()))
      return;
    if (const auto it = exported->find(name); it != exported->end()) {
      it->second.enabled = object->isEnabled(name);
      detail::notifyDerived(runtime, it->second.id);
    }
  });
  object->onSourcesChanged(sync);
  sync();
}

} // namespace Lattice
