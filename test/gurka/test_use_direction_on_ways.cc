#include "gurka.h"
#include "mjolnir/osmdata.h"
#include "mjolnir/util.h"

#include <gtest/gtest.h>

#if !defined(VALHALLA_SOURCE_DIR)
#define VALHALLA_SOURCE_DIR
#endif

using namespace valhalla;

class UseDirectionOnWays : public ::testing::Test {
protected:
  static gurka::map map;

  static void SetUpTestSuite() {

    const std::string ascii_map = R"(
         A--B
            |
         D--C
         |
         E
    )";

    const gurka::ways ways = {
        {"AB", {{"highway", "primary"}, {"ref", "US 30;US 222"}, {"direction", "East;North"}}},
        {"BC", {{"highway", "primary"}, {"int_ref", "I-95;US 40"}, {"int_direction", "North;East"}}},
        {"CD",
         {{"highway", "primary"},
          {"ref", "US 15"},
          {"direction", "South"},
          {"int_ref", "I-80;US 15"},
          {"int_direction", "West;South"}}},
        {"DE",
         {{"highway", "primary"},
          {"ref", "US 119"},
          {"direction", "South"},
          {"int_ref", "I-99;US XX;US 119"},
          {"int_direction", "North;;South"}}},
    };

    const auto layout = gurka::detail::map_to_coordinates(ascii_map, 100);
    map = gurka::buildtiles(layout, ways, {}, {}, "test/data/use_direction_on_ways",
                            {{"mjolnir.data_processing.use_direction_on_ways", "true"}});
  }
};

gurka::map UseDirectionOnWays::map = {};

/*************************************************************/

TEST_F(UseDirectionOnWays, CheckNamesAndRefs) {
  auto result = gurka::do_action(valhalla::Options::route, map, {"A", "E"}, "auto");
  gurka::assert::osrm::expect_steps(result, {"AB", "BC", "CD", "DE"});
  gurka::assert::raw::expect_path(result,
                                  {"AB/US 30 East/US 222 North", "BC/I-95 North/US 40 East",
                                   "CD/US 15 South/I-80 West", "DE/US 119 South/I-99 North/US XX"});

  // test direction is used correctly
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(0).street_name_size(), 3);
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(0).street_name(0).value(), "AB");
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(0).street_name(1).value(), "US 30 East");
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(0).street_name(2).value(), "US 222 North");

  // int_refs are copied to refs
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(1).street_name_size(), 3);
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(1).street_name(0).value(), "BC");
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(1).street_name(1).value(), "I-95 North");
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(1).street_name(2).value(), "US 40 East");

  // ensure dups are removed
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(2).street_name_size(), 3);
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(2).street_name(0).value(), "CD");
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(2).street_name(1).value(), "US 15 South");
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(2).street_name(2).value(), "I-80 West");

  // test empty directionals
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(3).street_name_size(), 4);
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(3).street_name(0).value(), "DE");
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(3).street_name(1).value(), "US 119 South");
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(3).street_name(2).value(), "I-99 North");
  EXPECT_EQ(result.directions().routes(0).legs(0).maneuver(3).street_name(3).value(), "US XX");
}

// The pronunciation of a way's direction must not be used for the next ways
TEST(UseDirectionOnWaysPronunciation, OnlyOnItsOwnWay) {
  const std::string ascii_map = R"(
       A--B--C
  )";
  gurka::ways ways = {
      {"AB", {{"highway", "primary"}, {"ref", "US 30"}, {"int_ref", "E 30"}}},
      {"BC", {{"highway", "primary"}, {"ref", "US 40"}, {"int_ref", "E 40"}}},
  };
  for (const std::string alphabet : {"", ":nt-sampa", ":katakana", ":jeita"}) {
    for (auto& way : ways) {
      way.second["ref:pronunciation" + alphabet] = way.first + " ref";
      way.second["int_ref:pronunciation" + alphabet] = way.first + " int_ref";
    }
    ways["AB"]["direction:pronunciation" + alphabet] = "east";
    ways["AB"]["int_direction:pronunciation" + alphabet] = "north";
  }

  const auto layout = gurka::detail::map_to_coordinates(ascii_map, 100);
  auto map = gurka::buildtiles(layout, ways, {}, {}, "test/data/use_direction_on_ways_pronunciation",
                               {{"mjolnir.data_processing.use_direction_on_ways", "true"}},
                               mjolnir::BuildStage::kInitialize, mjolnir::BuildStage::kParseWays);
  mjolnir::OSMData osmdata{};
  ASSERT_TRUE(osmdata.read_from_temp_files(map.config.get<std::string>("mjolnir.tile_dir")));

  for (const auto& [way, expected] :
       std::map<std::string, std::string>{{"AB", "AB ref east;AB int_ref north"},
                                          {"BC", "BC ref;BC int_ref"}}) {
    const auto range = osmdata.pronunciations.equal_range(map.way_osm_ids.at(way));
    EXPECT_EQ(std::distance(range.first, range.second), 4) << way;
    for (auto it = range.first; it != range.second; ++it) {
      EXPECT_EQ(osmdata.name_offset_map.name(it->second.name_offset_), expected)
          << way << " alphabet " << static_cast<int>(it->second.key_.alpha_);
    }
  }
}
