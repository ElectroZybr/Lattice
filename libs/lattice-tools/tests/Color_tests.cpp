#include <lattice-test/Tests.hpp>
#include <lattice-tools/Color.hpp>

namespace Lattice {

TEST(Color_HexParsing, Fixture,
     "Hex colors should parse in any case, with or without alpha, and refuse "
     "anything else.") {
  REQUIRE(parseHexColor("#7aA2f7") == 0x7aa2f7ffu);
  REQUIRE(parseHexColor("#7aa2f780") == 0x7aa2f780u);
  REQUIRE(!parseHexColor("7aa2f7"));
  REQUIRE(!parseHexColor("#7aa2f"));
  REQUIRE(!parseHexColor("#7aa2fg"));
}

} // namespace Lattice
