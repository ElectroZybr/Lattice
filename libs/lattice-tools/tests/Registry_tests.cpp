#include <lattice-test/Tests.hpp>
#include <lattice-tools/ObjectRegistry.hpp>

#include <limits>
#include <optional>
#include <string>

namespace Lattice {

struct RegistryDummy {
  std::string name;
  void *node = nullptr;
};

struct ScopedObject {
  std::string name;
  uint32_t parent = std::numeric_limits<uint32_t>::max();
};

struct ScopedKey {
  std::string name;
  uint32_t parent = 0;

  bool operator==(const ScopedKey &other) const = default;
};

struct ScopedKeyHash {
  size_t operator()(const ScopedKey &key) const noexcept {
    return std::hash<std::string>{}(key.name) ^
           (static_cast<size_t>(key.parent) * 0x9E3779B97F4A7C15ull);
  }
};

using TestRegistry = ObjectRegistry<RegistryDummy, uint32_t, std::string>;

TEST(Registry_Create, Fixture,
     "create должен добавлять объект и возвращать его id.") {
  TestRegistry registry;

  const uint32_t a = registry.create({"first"});
  const uint32_t b = registry.create({"second"});

  REQUIRE(a != b);
  REQUIRE(registry.size() == 2);
  REQUIRE(registry.get(a));
  REQUIRE(registry.get(b));
}

TEST(Registry_Get, Fixture, "get должен получать объект напрямую по id.") {
  TestRegistry registry;

  const uint32_t id = registry.create({"first"});
  const RegistryDummy *object = registry.get(id);

  REQUIRE(object);
  REQUIRE(object->name == "first");
}

TEST(Registry_Find, Fixture, "find должен находить объект по имени.") {
  TestRegistry registry;

  const uint32_t id = registry.create({"first"});

  REQUIRE(registry.find("first") == id);
  REQUIRE(registry.has("first"));
  REQUIRE(!registry.has("unknown"));
}

TEST(Registry_GetUnknown, Fixture,
     "get неизвестного id должен возвращать nullptr.") {
  TestRegistry registry;

  REQUIRE(registry.get(99) == nullptr);
  REQUIRE(registry.get(std::numeric_limits<uint32_t>::max()) == nullptr);
}

TEST(Registry_RequireUnknown, Fixture,
     "require неизвестного id должен бросать исключение.") {
  TestRegistry registry;

  bool thrown = false;

  try {
    registry.require(99);
  } catch (const ExceptionBase &error) {
    thrown = true;
    REQUIRE(error.tag() == "ObjectRegistry");
    REQUIRE(error.source().line() != 0);
  }

  REQUIRE(thrown);
}

TEST(Registry_Alias, Fixture,
     "alias должен добавлять дополнительное имя объекта.") {
  TestRegistry registry;

  const uint32_t id = registry.create({"first"});
  registry.alias(id, "alias");

  REQUIRE(registry.find("first") == id);
  REQUIRE(registry.find("alias") == id);
}

TEST(Registry_Destroy, Fixture,
     "destroy должен освобождать слот и удалять его имена.") {
  TestRegistry registry;

  const uint32_t id = registry.create({"first"});
  registry.alias(id, "alias");

  registry.destroy(id);

  REQUIRE(registry.get(id) == nullptr);
  REQUIRE(!registry.has("first"));
  REQUIRE(!registry.has("alias"));
}

TEST(Registry_ReusesId, Fixture,
     "create должен переиспользовать освобождённый id.") {
  TestRegistry registry;

  const uint32_t first = registry.create({"first"});
  registry.create({"second"});

  registry.destroy(first);

  const uint32_t reused = registry.create({"third"});

  REQUIRE(reused == first);
  REQUIRE(registry.get(reused));
  REQUIRE(registry.get(reused)->name == "third");
}

TEST(Registry_Clear, Fixture, "clear должен удалить все объекты и имена.") {
  TestRegistry registry;

  registry.create({"first"});
  registry.create({"second"});

  registry.clear();

  REQUIRE(registry.size() == 0);
  REQUIRE(!registry.has("first"));
  REQUIRE(!registry.has("second"));
}

TEST(Registry_CreateDuplicate, Fixture,
     "create дублирующегося имени должен бросать исключение.") {
  TestRegistry registry;

  registry.create({"first"});

  bool thrown = false;

  try {
    registry.create({"first"});
  } catch (const ExceptionBase &) {
    thrown = true;
  }

  REQUIRE(thrown);
  REQUIRE(registry.size() == 1);
  REQUIRE(registry.find("first") == 0);
}

TEST(Registry_AliasDuplicate, Fixture,
     "alias существующего имени должен бросать исключение.") {
  TestRegistry registry;

  const auto a = registry.create({"first"});
  const auto b = registry.create({"second"});

  registry.alias(a, "alias");

  bool thrown = false;

  try {
    registry.alias(b, "alias");
  } catch (const ExceptionBase &) {
    thrown = true;
  }

  REQUIRE(thrown);
  REQUIRE(registry.find("alias") == a);
}

TEST(Objects_ScopedNamesAndAliases, Fixture) {
  ObjectRegistry<ScopedObject, uint32_t, ScopedKey, ScopedKeyHash> objects;
  const auto first =
      objects.create({"child", 10}, ScopedKey{"child", 10}, true);
  const auto otherParent =
      objects.create({"child", 20}, ScopedKey{"child", 20}, true);
  const auto replacement =
      objects.create({"child", 10}, ScopedKey{"child", 10}, true);
  REQUIRE(objects.find(ScopedKey{"child", 10}) == replacement);
  REQUIRE(objects.find(ScopedKey{"child", 20}) == otherParent);
  REQUIRE(objects.get(first));

  objects.alias(first, ScopedKey{"alias", 10}, true);
  objects.alias(replacement, ScopedKey{"alias", 10}, true);
  objects.alias(replacement, ScopedKey{"secondAlias", 20}, true);
  objects.destroy(first);
  REQUIRE(objects.find(ScopedKey{"child", 10}) == replacement);
  REQUIRE(objects.find(ScopedKey{"alias", 10}) == replacement);

  objects.destroy(replacement);
  REQUIRE(!objects.has(ScopedKey{"child", 10}));
  REQUIRE(!objects.has(ScopedKey{"alias", 10}));
  REQUIRE(!objects.has(ScopedKey{"secondAlias", 20}));
  REQUIRE(objects.find(ScopedKey{"child", 20}) == otherParent);
}

TEST(Objects_UnnamedAndRepeatedDestroy, Fixture) {
  constexpr uint32_t InvalidId = std::numeric_limits<uint32_t>::max();
  ObjectRegistry<ScopedObject, uint32_t, ScopedKey, ScopedKeyHash> objects;
  const auto first = objects.create({"", InvalidId}, std::nullopt, true);
  const auto second = objects.create({"", InvalidId}, std::nullopt, true);
  REQUIRE(first != second);
  REQUIRE(!objects.has(ScopedKey{"", InvalidId}));
  objects.destroy(first);
  objects.destroy(first);
  const auto reused =
      objects.create({"new", InvalidId}, ScopedKey{"new", InvalidId}, true);
  const auto next =
      objects.create({"next", InvalidId}, ScopedKey{"next", InvalidId}, true);
  REQUIRE(reused == first);
  REQUIRE(next != reused);
  REQUIRE(objects.require(reused).name == "new");
  REQUIRE(objects.get(second));
}

TEST(Registry_DuplicatePreservesFreeId, Fixture) {
  TestRegistry registry;
  registry.create({"first"});
  const auto free = registry.create({"second"});
  registry.destroy(free);
  bool thrown = false;
  try {
    registry.create({"first"});
  } catch (const ExceptionBase &) {
    thrown = true;
  }
  REQUIRE(thrown);
  REQUIRE(registry.create({"third"}) == free);
}

} // namespace Lattice
