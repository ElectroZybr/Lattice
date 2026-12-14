#include <lattice-test/Tests.hpp>
#include <lattice-tools/Document.hpp>
#include <lattice-tools/FileSet.hpp>
#include <lattice-tools/FileVariants.hpp>

#include <stdexcept>
#include <unordered_map>

namespace Lattice {

namespace {

class MemoryIO final : public DocumentIO {
public:
  Document read(const std::filesystem::path &path) const override {
    const auto it = files.find(path.string());
    if (it == files.end())
      throw std::runtime_error("missing");
    return it->second;
  }

  void write(const std::filesystem::path &path,
             const Document &document) const override {
    files[path.string()] = document;
  }

  bool supports(const std::filesystem::path &path) const override {
    return path.extension() == ".toml";
  }

  mutable std::unordered_map<std::string, Document> files;
};

} // namespace

TEST(Document_DocumentIOAndFileVariants, Fixture,
     "Document, DocumentIO, FileVariants and FileSet contracts work "
     "header-only") {
  Document doc{
      Object{{"binds", Object{{"fire", Value{std::string("Space")}}}}}};
  doc.locations.emplace("binds.fire", "2:1");
  REQUIRE(doc.section("binds") != nullptr);
  REQUIRE(doc.get("missing") == nullptr);
  REQUIRE(doc.location("binds.fire") == "2:1");

  MemoryIO io;
  DocumentIO &contract = io;
  REQUIRE(contract.supports("binds.toml"));
  contract.write("binds.toml", doc);
  REQUIRE(contract.read("binds.toml").section("binds") != nullptr);

  int variantChanges = 0;
  FileVariants variants{
      {".css"},
      [](const std::filesystem::path &p) -> ParamResult {
        if (p.filename() == "bad.css")
          return reject(ParamError::Invalid, "rejected");
        return {};
      },
      {.capture = [&] { return doc; }, .changes = [] { return int64_t{3}; }}};
  variants.onChanged([&] { ++variantChanges; });
  variants.setSources({{"bad", "bad.css"}, {"theme", "theme.css"}});
  REQUIRE(variants.editable());
  REQUIRE(variants.changes() == 3);
  REQUIRE(variants.capture().section("binds") != nullptr);
  REQUIRE((variants.options() == std::vector<std::string>{"bad", "theme"}));
  REQUIRE(!variants.choose("bad"));
  REQUIRE(variants.selected().empty());
  REQUIRE(variants.chosen().empty());
  REQUIRE(variants.choose("theme"));
  REQUIRE(variants.chosen() == "theme");
  REQUIRE(variants.selected() == "theme.css");
  REQUIRE(variants.selectedPath() == "theme.css");
  REQUIRE(variantChanges == 1);
  variants.setDeferred(true);
  REQUIRE(variants.choose("bad"));
  REQUIRE(variants.chosen() == "bad");
  REQUIRE(variants.selected() == "theme.css");
  variants.setDeferred(false);

  std::vector<std::pair<std::string, bool>> events;
  int setChanges = 0;
  int sourceSyncs = 0;
  FileSet set{{".css"},
              [&](const std::filesystem::path &p, bool enabled) -> ParamResult {
                if (p.filename() == "broken.css")
                  return reject(ParamError::Invalid, "bad snippet");
                events.emplace_back(p.generic_string(), enabled);
                return {};
              }};
  set.onChanged([&] { ++setChanges; });
  set.onSourcesChanged([&] { ++sourceSyncs; });
  set.setSources(
      {{"alpha", "alpha.css"}, {"beta", "beta.css"}, {"broken", "broken.css"}});
  REQUIRE(sourceSyncs == 1);
  REQUIRE(!set.setEnabled("broken", true));
  REQUIRE(!set.setEnabled("missing", true));
  REQUIRE(set.setEnabled("alpha", true));
  REQUIRE(set.setEnabled("beta", true));
  REQUIRE(setChanges == 2);
  REQUIRE((set.selected() ==
           std::vector<std::filesystem::path>{"alpha.css", "beta.css"}));

  // Refreshing sources keeps enabled state for surviving keys and notifies on
  // removed enabled keys.
  set.setSources({{"alpha", "user/alpha.css"}, {"gamma", "gamma.css"}});
  REQUIRE(sourceSyncs == 2);
  REQUIRE(setChanges == 3);
  REQUIRE(
      (set.selected() == std::vector<std::filesystem::path>{"user/alpha.css"}));
  REQUIRE((events == std::vector<std::pair<std::string, bool>>{
                         {"alpha.css", true},
                         {"beta.css", true},
                         {"beta.css", false},
                         {"user/alpha.css", true}}));
}

} // namespace Lattice
