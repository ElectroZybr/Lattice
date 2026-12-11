#include <Lattice/Composition.hpp>

#include <lattice-test/Tests.hpp>

class DynamicLibrary;

namespace Lattice {

class NodeSystem;
class NodeRegistry;
class NodeFactory;
class Builder;
class Choices;
class NodeContext;
class NodeQuery;
class NodeOps;
class DependencyGraph;
class Blueprints;
class PackageManager;

template <class T>
inline constexpr bool isIncomplete = !requires { sizeof(T); };

static_assert(isIncomplete<NodeSystem>);
static_assert(isIncomplete<NodeRegistry>);
static_assert(isIncomplete<NodeFactory>);
static_assert(isIncomplete<Builder>);
static_assert(isIncomplete<Choices>);
static_assert(isIncomplete<NodeContext>);
static_assert(isIncomplete<NodeQuery>);
static_assert(isIncomplete<NodeOps>);
static_assert(isIncomplete<DependencyGraph>);
static_assert(isIncomplete<Blueprints>);
static_assert(isIncomplete<PackageManager>);
static_assert(isIncomplete<::DynamicLibrary>);

TEST(HeaderBoundary_CompositionHidesInternals, Fixture,
     "Composition.hpp не раскрывает внутренние классы ядра Lattice.") {
  REQUIRE(isIncomplete<NodeSystem>);
  REQUIRE(isIncomplete<NodeRegistry>);
  REQUIRE(isIncomplete<NodeFactory>);
  REQUIRE(isIncomplete<Builder>);
  REQUIRE(isIncomplete<Blueprints>);
  REQUIRE(isIncomplete<::DynamicLibrary>);
}

} // namespace Lattice
