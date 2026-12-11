#include <lattice-test/Tests.hpp>
#include <lattice-tools/Document.hpp>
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
     "Document, DocumentIO and FileVariants contracts work header-only") {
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

  FileVariants variants{
      "style",
      {".css"},
      [](const std::filesystem::path &p) -> ParamResult {
        if (p.filename() == "bad.css")
          return reject(ParamError::Invalid, "rejected");
        return {};
      },
      {.capture = [&] { return doc; }, .changes = [] { return int64_t{3}; }}};
  REQUIRE(variants.editable());
  REQUIRE(variants.changes() == 3);
  REQUIRE(variants.capture().section("binds") != nullptr);
  REQUIRE(!variants.select("bad.css"));
  REQUIRE(variants.selected().empty());
  REQUIRE(variants.select("theme.css"));
  REQUIRE(variants.selected() == "theme.css");
}

} // namespace Lattice
