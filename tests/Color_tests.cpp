#include <Lattice/tests/RuntimeFixture.hpp>
#include <lattice-test/Tests.hpp>
#include <lattice-tools/Color.hpp>

namespace Lattice {

TEST(Color_HexParsing, Fixture,
    "Hex colors should parse in any case, with or without alpha, and refuse anything else.") {
    REQUIRE(parseHexColor("#7aA2f7") == 0x7aa2f7ffu);
    REQUIRE(parseHexColor("#7aa2f780") == 0x7aa2f780u);
    REQUIRE(!parseHexColor("7aa2f7"));
    REQUIRE(!parseHexColor("#7aa2f"));
    REQUIRE(!parseHexColor("#7aa2fg"));
}

TEST(Color_RgbParameterCodec, RuntimeFixture,
    "Rgb should be read as #rrggbb, keep floats after a set and refuse text that is no color.") {
    Rgb color = Rgb::hex(0xf2f2f5);
    const ExportId id = fixture.build(fixture.root).param("color", color);

    REQUIRE(fixture.run_ctx.nodes.exports.value(id).get<std::string>() == "#f2f2f5");
    REQUIRE(fixture.run_ctx.nodes.exports.set(id, Value{"#FF8000"}));
    REQUIRE(color.r == 1.0f);
    REQUIRE(color.g == 128.0f / 255.0f);
    REQUIRE(color.b == 0.0f);
    REQUIRE(!fixture.run_ctx.nodes.exports.set(id, Value{"#ff8000 bold"}));
    REQUIRE(!fixture.run_ctx.nodes.exports.set(id, Value{glm::vec3{1.0f}}));
    REQUIRE(color.hex() == 0xff8000u);
}

}
